/*
 * TI AM335x (Sitara) system-on-chip, as on the BeagleBone
 *
 * A Cortex-A8 with its interrupt controller, timers, UARTs, I2C, GPIO,
 * real-time clock, SD card controller and Ethernet switch. Not here yet:
 * USB, the display controller, the EDMA engine, the PRU and the ADC.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/unimp.h"
#include "qapi/error.h"
#include "qemu/module.h"
#include "qemu/units.h"
#include "system/address-spaces.h"
#include "system/system.h"
#include "target/arm/cpu-qom.h"

#define AM335X_SRAM_BASE        0x402f0000
#define AM335X_OCMC_RAM_BASE    0x40300000
#define AM335X_PRCM_BASE        0x44e00000
#define AM335X_RTC_BASE         0x44e3e000
#define AM335X_SCM_BASE         0x44e10000
#define AM335X_TIMER_1MS_BASE   0x44e31000
#define AM335X_USB_BASE         0x47400000
#define AM335X_MMC0_BASE        0x48060000
#define AM335X_INTC_BASE        0x48200000
#define AM335X_CPSW_BASE        0x4a100000

static const struct {
    hwaddr base;
    int irq;
    int clk;                        /* of the PRCM */
} am335x_timer[AM335X_NUM_TIMERS] = {
    { 0x44e05000, 66, 0 },          /* DMTimer 0 */
    { 0x48040000, 68, 2 },          /* DMTimer 2 */
    { 0x48042000, 69, 3 },
    { 0x48044000, 92, 4 },
    { 0x48046000, 93, 5 },
    { 0x48048000, 94, 6 },
    { 0x4804a000, 95, 7 },          /* DMTimer 7 */
}, am335x_uart[AM335X_NUM_UARTS] = {
    { 0x44e09000, 72 }, { 0x48022000, 73 }, { 0x48024000, 74 },
    { 0x481a6000, 44 }, { 0x481a8000, 45 }, { 0x481aa000, 46 },
}, am335x_i2c[AM335X_NUM_I2C] = {
    { 0x44e0b000, 70 }, { 0x4802a000, 71 }, { 0x4819c000, 30 },
}, am335x_gpio[AM335X_NUM_GPIOS] = {
    { 0x44e07000, 96 }, { 0x4804c000, 98 },
    { 0x481ac000, 32 }, { 0x481ae000, 62 },
};

static DeviceState *am335x_child(AM335xState *s, const char *name,
                                 const char *type)
{
    Object *child = object_new(type);

    object_property_add_child(OBJECT(s), name, child);
    object_unref(child);
    return DEVICE(child);
}

static void am335x_init(Object *obj)
{
    AM335xState *s = AM335X(obj);

    object_initialize_child(obj, "cpu", &s->cpu,
                            ARM_CPU_TYPE_NAME("cortex-a8"));
    s->intc = am335x_child(s, "intc", TYPE_AM335X_INTC);
    s->prcm = am335x_child(s, "prcm", TYPE_AM335X_PRCM);
    s->scm = am335x_child(s, "scm", TYPE_AM335X_SCM);
    s->timer_1ms = am335x_child(s, "timer-1ms", TYPE_AM335X_TIMER_1MS);
    for (int i = 0; i < AM335X_NUM_TIMERS; i++) {
        s->timer[i] = am335x_child(s, "timer[*]", TYPE_AM335X_TIMER);
    }
    for (int i = 0; i < AM335X_NUM_UARTS; i++) {
        s->uart[i] = am335x_child(s, "uart[*]", TYPE_AM335X_UART);
    }
    for (int i = 0; i < AM335X_NUM_I2C; i++) {
        s->i2c[i] = am335x_child(s, "i2c[*]", TYPE_AM335X_I2C);
    }
    for (int i = 0; i < AM335X_NUM_GPIOS; i++) {
        s->gpio[i] = am335x_child(s, "gpio[*]", TYPE_AM335X_GPIO);
    }
    s->mmc0 = am335x_child(s, "mmc0", TYPE_AM335X_MMC);
    s->rtc = am335x_child(s, "rtc", TYPE_AM335X_RTC);
    s->cpsw = am335x_child(s, "cpsw", TYPE_AM335X_CPSW);
}

/* Turn a device on and give it its place and its first interrupt. */
static bool am335x_place(AM335xState *s, DeviceState *dev, hwaddr base,
                         int irq, Error **errp)
{
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    if (!sysbus_realize(sbd, errp)) {
        return false;
    }
    sysbus_mmio_map(sbd, 0, base);
    if (irq >= 0) {
        sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(s->intc, irq));
    }
    return true;
}

static void am335x_realize(DeviceState *dev, Error **errp)
{
    AM335xState *s = AM335X(dev);
    MemoryRegion *mem = get_system_memory();

    /* what the peripherals below don't cover reads as 0 */
    create_unimplemented_device("am335x.l4-wkup", 0x44c00000, 4 * MiB);
    create_unimplemented_device("am335x.l3", 0x47000000, 16 * MiB);
    create_unimplemented_device("am335x.l4-per", 0x48000000, 16 * MiB);
    create_unimplemented_device("am335x.edma", 0x49000000, 16 * MiB);
    create_unimplemented_device("am335x.l4-fast", 0x4a000000, 16 * MiB);
    create_unimplemented_device("am335x.emif", 0x4c000000, 16 * MiB);
    create_unimplemented_device("am335x.gpmc", 0x50000000, 16 * MiB);
    create_unimplemented_device("am335x.crypto", 0x53000000, 16 * MiB);
    create_unimplemented_device("am335x.sgx", 0x56000000, 16 * MiB);
    create_unimplemented_device("am335x.usb", AM335X_USB_BASE, 32 * KiB);

    memory_region_init_ram(&s->sram, OBJECT(dev), "am335x.sram", 64 * KiB,
                           &error_fatal);
    memory_region_add_subregion(mem, AM335X_SRAM_BASE, &s->sram);
    memory_region_init_ram(&s->ocmc_ram, OBJECT(dev), "am335x.ocmc-ram",
                           64 * KiB, &error_fatal);
    memory_region_add_subregion(mem, AM335X_OCMC_RAM_BASE, &s->ocmc_ram);

    /* software starts as the boot ROM leaves it: not in secure mode */
    object_property_set_bool(OBJECT(&s->cpu), "has_el3", false, &error_abort);
    if (!qdev_realize(DEVICE(&s->cpu), NULL, errp)) {
        return;
    }
    if (!am335x_place(s, s->intc, AM335X_INTC_BASE, -1, errp) ||
        !am335x_place(s, s->prcm, AM335X_PRCM_BASE, -1, errp) ||
        !am335x_place(s, s->scm, AM335X_SCM_BASE, -1, errp)) {
        return;
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(s->intc), 0,
                       qdev_get_gpio_in(DEVICE(&s->cpu), ARM_CPU_IRQ));
    sysbus_connect_irq(SYS_BUS_DEVICE(s->intc), 1,
                       qdev_get_gpio_in(DEVICE(&s->cpu), ARM_CPU_FIQ));

    qdev_connect_clock_in(s->timer_1ms, "clk",
                          qdev_get_clock_out(s->prcm, "timer1-clk"));
    if (!am335x_place(s, s->timer_1ms, AM335X_TIMER_1MS_BASE, 67, errp)) {
        return;
    }
    for (int i = 0; i < AM335X_NUM_TIMERS; i++) {
        g_autofree char *clk = g_strdup_printf("timer%d-clk",
                                               am335x_timer[i].clk);

        qdev_connect_clock_in(s->timer[i], "clk",
                              qdev_get_clock_out(s->prcm, clk));
        if (!am335x_place(s, s->timer[i], am335x_timer[i].base,
                          am335x_timer[i].irq, errp)) {
            return;
        }
    }
    for (int i = 0; i < AM335X_NUM_UARTS; i++) {
        qdev_prop_set_chr(s->uart[i], "chardev", serial_hd(i));
        if (!am335x_place(s, s->uart[i], am335x_uart[i].base,
                          am335x_uart[i].irq, errp)) {
            return;
        }
    }
    for (int i = 0; i < AM335X_NUM_I2C; i++) {
        if (!am335x_place(s, s->i2c[i], am335x_i2c[i].base,
                          am335x_i2c[i].irq, errp)) {
            return;
        }
    }
    for (int i = 0; i < AM335X_NUM_GPIOS; i++) {
        if (!am335x_place(s, s->gpio[i], am335x_gpio[i].base,
                          am335x_gpio[i].irq, errp)) {
            return;
        }
        sysbus_connect_irq(SYS_BUS_DEVICE(s->gpio[i]), 1,
                           qdev_get_gpio_in(s->intc, am335x_gpio[i].irq + 1));
    }

    if (!am335x_place(s, s->mmc0, AM335X_MMC0_BASE, 64, errp)) {
        return;
    }
    object_property_add_alias(OBJECT(dev), "sd-bus", OBJECT(s->mmc0),
                              "sd-bus");

    if (!am335x_place(s, s->rtc, AM335X_RTC_BASE, 75, errp)) {
        return;
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(s->rtc), 1,
                       qdev_get_gpio_in(s->intc, 76));

    qemu_configure_nic_device(s->cpsw, true, NULL);
    if (!am335x_place(s, s->cpsw, AM335X_CPSW_BASE, 40, errp)) {
        return;
    }
    for (int i = 1; i < 4; i++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(s->cpsw), i,
                           qdev_get_gpio_in(s->intc, 40 + i));
    }
    am335x_scm_set_mac(s->scm, am335x_cpsw_get_mac(s->cpsw));
}

static void am335x_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "TI AM335x system-on-chip";
    dc->realize = am335x_realize;
    /* it takes the serial ports and the network card of the machine */
    dc->user_creatable = false;
}

static const TypeInfo am335x_types[] = {
    {
        .name = TYPE_AM335X,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(AM335xState),
        .instance_init = am335x_init,
        .class_init = am335x_class_init,
    },
};

DEFINE_TYPES(am335x_types)
