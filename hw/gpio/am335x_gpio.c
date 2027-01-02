/*
 * TI AM335x GPIO bank, 32 pins
 *
 * See the AM335x Technical Reference Manual (SPRUH73), chapter 25.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"

#define GPIO_PINS           32

#define GPIO_REVISION       0x000
#define GPIO_SYSCONFIG      0x010
#define GPIO_EOI            0x020
#define GPIO_IRQRAW_0       0x024
#define GPIO_IRQRAW_1       0x028
#define GPIO_IRQSTATUS_0    0x02c
#define GPIO_IRQSTATUS_1    0x030
#define GPIO_IRQSET_0       0x034
#define GPIO_IRQSET_1       0x038
#define GPIO_IRQCLR_0       0x03c
#define GPIO_IRQCLR_1       0x040
#define GPIO_IRQWAKEN_0     0x044
#define GPIO_IRQWAKEN_1     0x048
#define GPIO_SYSSTATUS      0x114
#define GPIO_CTRL           0x130
#define GPIO_OE             0x134
#define GPIO_DATAIN         0x138
#define GPIO_DATAOUT        0x13c
#define GPIO_LEVELDETECT0   0x140
#define GPIO_LEVELDETECT1   0x144
#define GPIO_RISINGDETECT   0x148
#define GPIO_FALLINGDETECT  0x14c
#define GPIO_DEBOUNCENABLE  0x150
#define GPIO_DEBOUNCINGTIME 0x154
#define GPIO_CLEARDATAOUT   0x190
#define GPIO_SETDATAOUT     0x194
#define GPIO_REGS           (0x198 / 4)

OBJECT_DECLARE_SIMPLE_TYPE(AM335xGpioState, AM335X_GPIO)

struct AM335xGpioState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq[2];
    qemu_irq out[GPIO_PINS];

    uint32_t input;             /* the pins as the board drives them */
    uint32_t irqstatus[2];
    uint32_t irqenable[2];
    uint32_t regs[GPIO_REGS];
};

static uint32_t gpio_pins(AM335xGpioState *s)
{
    uint32_t oe = s->regs[GPIO_OE / 4];     /* 1: input */

    return (s->input & oe) | (s->regs[GPIO_DATAOUT / 4] & ~oe);
}

static void gpio_update(AM335xGpioState *s, uint32_t old)
{
    uint32_t pins = gpio_pins(s);
    uint32_t event = (~old & pins & s->regs[GPIO_RISINGDETECT / 4]) |
                     (old & ~pins & s->regs[GPIO_FALLINGDETECT / 4]) |
                     (~pins & s->regs[GPIO_LEVELDETECT0 / 4]) |
                     (pins & s->regs[GPIO_LEVELDETECT1 / 4]);
    uint32_t changed = old ^ pins;

    for (int i = 0; i < 2; i++) {
        s->irqstatus[i] |= event & s->irqenable[i];
        qemu_set_irq(s->irq[i], !!(s->irqstatus[i] & s->irqenable[i]));
    }
    while (changed) {
        int n = ctz32(changed);

        changed &= changed - 1;
        qemu_set_irq(s->out[n], (pins >> n) & 1);
    }
}

static void gpio_set_input(void *opaque, int n, int level)
{
    AM335xGpioState *s = opaque;
    uint32_t old = gpio_pins(s);

    s->input = deposit32(s->input, n, 1, !!level);
    gpio_update(s, old);
}

static uint64_t gpio_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xGpioState *s = opaque;

    switch (offset) {
    case GPIO_REVISION:
        return 0x50600801;
    case GPIO_SYSSTATUS:
        return 1;                   /* reset done */
    case GPIO_IRQRAW_0:
    case GPIO_IRQRAW_1:
        return s->irqstatus[(offset - GPIO_IRQRAW_0) / 4];
    case GPIO_IRQSTATUS_0:
    case GPIO_IRQSTATUS_1:
        return s->irqstatus[(offset - GPIO_IRQSTATUS_0) / 4] &
               s->irqenable[(offset - GPIO_IRQSTATUS_0) / 4];
    case GPIO_IRQSET_0:
    case GPIO_IRQSET_1:
        return s->irqenable[(offset - GPIO_IRQSET_0) / 4];
    case GPIO_IRQCLR_0:
    case GPIO_IRQCLR_1:
        return s->irqenable[(offset - GPIO_IRQCLR_0) / 4];
    case GPIO_DATAIN:
        return gpio_pins(s);
    case GPIO_CLEARDATAOUT:
    case GPIO_SETDATAOUT:
        return s->regs[GPIO_DATAOUT / 4];
    default:
        if (offset / 4 < GPIO_REGS) {
            return s->regs[offset / 4];
        }
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void gpio_reset(DeviceState *dev)
{
    AM335xGpioState *s = AM335X_GPIO(dev);
    uint32_t old = gpio_pins(s);

    memset(s->irqstatus, 0, sizeof(s->irqstatus));
    memset(s->irqenable, 0, sizeof(s->irqenable));
    memset(s->regs, 0, sizeof(s->regs));
    s->regs[GPIO_OE / 4] = 0xffffffff;
    gpio_update(s, old);
}

static void gpio_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    AM335xGpioState *s = opaque;
    uint32_t old = gpio_pins(s);

    switch (offset) {
    case GPIO_SYSCONFIG:
        if (value & 2) {
            gpio_reset(DEVICE(s));
            old = gpio_pins(s);
        }
        s->regs[offset / 4] = value & ~2;
        break;
    case GPIO_IRQRAW_0:
    case GPIO_IRQRAW_1:
        s->irqstatus[(offset - GPIO_IRQRAW_0) / 4] |= value;
        break;
    case GPIO_IRQSTATUS_0:
    case GPIO_IRQSTATUS_1:
        s->irqstatus[(offset - GPIO_IRQSTATUS_0) / 4] &= ~value;
        break;
    case GPIO_IRQSET_0:
    case GPIO_IRQSET_1:
        s->irqenable[(offset - GPIO_IRQSET_0) / 4] |= value;
        break;
    case GPIO_IRQCLR_0:
    case GPIO_IRQCLR_1:
        s->irqenable[(offset - GPIO_IRQCLR_0) / 4] &= ~value;
        break;
    case GPIO_CLEARDATAOUT:
        s->regs[GPIO_DATAOUT / 4] &= ~value;
        break;
    case GPIO_SETDATAOUT:
        s->regs[GPIO_DATAOUT / 4] |= value;
        break;
    case GPIO_EOI:
    case GPIO_DATAIN:
    case GPIO_SYSSTATUS:
        break;
    default:
        if (offset / 4 < GPIO_REGS) {
            s->regs[offset / 4] = value;
            break;
        }
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
    gpio_update(s, old);
}

static const MemoryRegionOps gpio_ops = {
    .read = gpio_read,
    .write = gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static const VMStateDescription vmstate_gpio = {
    .name = TYPE_AM335X_GPIO,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(input, AM335xGpioState),
        VMSTATE_UINT32_ARRAY(irqstatus, AM335xGpioState, 2),
        VMSTATE_UINT32_ARRAY(irqenable, AM335xGpioState, 2),
        VMSTATE_UINT32_ARRAY(regs, AM335xGpioState, GPIO_REGS),
        VMSTATE_END_OF_LIST()
    }
};

static void gpio_init(Object *obj)
{
    AM335xGpioState *s = AM335X_GPIO(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &gpio_ops, s, TYPE_AM335X_GPIO,
                          0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq[0]);
    sysbus_init_irq(sbd, &s->irq[1]);
    qdev_init_gpio_in(DEVICE(obj), gpio_set_input, GPIO_PINS);
    qdev_init_gpio_out(DEVICE(obj), s->out, GPIO_PINS);
}

static void gpio_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x GPIO bank";
    dc->vmsd = &vmstate_gpio;
    device_class_set_legacy_reset(dc, gpio_reset);
}

static const TypeInfo am335x_gpio_types[] = {
    {
        .name = TYPE_AM335X_GPIO,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xGpioState),
        .instance_init = gpio_init,
        .class_init = gpio_class_init,
    },
};

DEFINE_TYPES(am335x_gpio_types)
