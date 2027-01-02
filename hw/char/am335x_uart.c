/*
 * TI AM335x UART
 *
 * A 16550 with 32-bit register spacing and more registers: when LCR is
 * 0xBF ("configuration mode B") other registers take the place of FCR,
 * MCR, LSR, MSR and SPR, and above them are the registers of the OMAP.
 * See the AM335x Technical Reference Manual (SPRUH73), chapter 19.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "chardev/char-fe.h"
#include "hw/arm/am335x.h"
#include "hw/char/serial.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"

#define UART_CLK_HZ         48000000

/* the 16550's registers */
#define R_IIR_FCR           2
#define R_LCR               3
#define R_MCR               4
#define R_LSR               5
#define R_MSR               6
#define R_SPR               7

#define LCR_MODE_B          0xbf
#define MCR_TCR_TLR         0x40
#define EFR_ENHANCED        0x10

#define R_MDR1              (0x20 / 4)
#define R_MDR2              (0x24 / 4)
#define R_SCR               (0x40 / 4)
#define R_SSR               (0x44 / 4)
#define R_MVR               (0x50 / 4)
#define R_SYSC              (0x54 / 4)
#define R_SYSS              (0x58 / 4)
#define R_WER               (0x5c / 4)
#define R_RXFIFO_LVL        (0x64 / 4)
#define R_TXFIFO_LVL        (0x68 / 4)
#define R_MAX               (0x100 / 4)

OBJECT_DECLARE_SIMPLE_TYPE(AM335xUartState, AM335X_UART)

struct AM335xUartState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    SerialState serial;

    uint8_t efr;
    uint8_t mcr_high;           /* MCR bits 5 to 7, which a 16550 lacks */
    uint8_t xon_xoff[4];
    uint8_t tcr;
    uint8_t tlr;
    uint32_t regs[R_MAX];       /* from MDR1 up */
};

static bool uart_tcr_tlr(AM335xUartState *s)
{
    return (s->efr & EFR_ENHANCED) && (s->mcr_high & MCR_TCR_TLR);
}

static uint64_t uart_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xUartState *s = opaque;
    int reg = offset / 4;

    if (reg < 8) {
        if (reg >= R_MSR && uart_tcr_tlr(s)) {
            return reg == R_MSR ? s->tcr : s->tlr;
        }
        if (s->serial.lcr == LCR_MODE_B) {
            if (reg == R_IIR_FCR) {
                return s->efr;
            }
            if (reg >= R_MCR) {
                return s->xon_xoff[reg - R_MCR];
            }
        }
        return serial_io_ops.read(&s->serial, reg, 1) |
               (reg == R_MCR ? s->mcr_high : 0);
    }

    switch (reg) {
    case R_SSR:                     /* there is always room to send */
    case R_TXFIFO_LVL:
        return 0;
    case R_MVR:
        return 0x47422e03;
    case R_SYSS:
        return 1;                   /* reset done */
    case R_RXFIFO_LVL:
        return fifo8_num_used(&s->serial.recv_fifo);
    default:
        return s->regs[reg];
    }
}

static void uart_reset(DeviceState *dev)
{
    AM335xUartState *s = AM335X_UART(dev);

    device_cold_reset(DEVICE(&s->serial));
    s->efr = 0;
    s->mcr_high = 0;
    memset(s->xon_xoff, 0, sizeof(s->xon_xoff));
    s->tcr = 0;
    s->tlr = 0;
    memset(s->regs, 0, sizeof(s->regs));
    s->regs[R_MDR1] = 7;            /* off */
    s->regs[R_WER] = 0xff;
}

static void uart_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    AM335xUartState *s = opaque;
    int reg = offset / 4;

    value &= 0xff;
    if (reg < 8) {
        if (reg >= R_MSR && uart_tcr_tlr(s)) {
            *(reg == R_MSR ? &s->tcr : &s->tlr) = value;
            return;
        }
        if (s->serial.lcr == LCR_MODE_B) {
            if (reg == R_IIR_FCR) {
                s->efr = value;
                return;
            }
            if (reg >= R_MCR) {
                s->xon_xoff[reg - R_MCR] = value;
                return;
            }
        }
        if (reg == R_MCR) {
            s->mcr_high = value & 0xe0;
            value &= 0x1f;
        }
        if (reg == R_LSR || reg == R_MSR) {
            return;                 /* read only */
        }
        serial_io_ops.write(&s->serial, reg, value, 1);
        return;
    }

    switch (reg) {
    case R_SYSC:
        if (value & 2) {
            uart_reset(DEVICE(s));
        }
        s->regs[reg] = value & ~2;
        break;
    case R_SSR:
    case R_MVR:
    case R_SYSS:
        break;
    default:
        s->regs[reg] = value;
        break;
    }
}

static const MemoryRegionOps uart_ops = {
    .read = uart_read,
    .write = uart_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static const VMStateDescription vmstate_uart = {
    .name = TYPE_AM335X_UART,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(serial, AM335xUartState, 0, vmstate_serial,
                       SerialState),
        VMSTATE_UINT8(efr, AM335xUartState),
        VMSTATE_UINT8(mcr_high, AM335xUartState),
        VMSTATE_UINT8_ARRAY(xon_xoff, AM335xUartState, 4),
        VMSTATE_UINT8(tcr, AM335xUartState),
        VMSTATE_UINT8(tlr, AM335xUartState),
        VMSTATE_UINT32_ARRAY(regs, AM335xUartState, R_MAX),
        VMSTATE_END_OF_LIST()
    }
};

static void uart_realize(DeviceState *dev, Error **errp)
{
    AM335xUartState *s = AM335X_UART(dev);

    qdev_prop_set_uint32(DEVICE(&s->serial), "baudbase", UART_CLK_HZ / 16);
    if (!qdev_realize(DEVICE(&s->serial), NULL, errp)) {
        return;
    }
    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->serial.irq);
}

static void uart_init(Object *obj)
{
    AM335xUartState *s = AM335X_UART(obj);

    object_initialize_child(obj, "serial", &s->serial, TYPE_SERIAL);
    qdev_alias_all_properties(DEVICE(&s->serial), obj);
    memory_region_init_io(&s->iomem, obj, &uart_ops, s, TYPE_AM335X_UART,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static void uart_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x UART";
    dc->realize = uart_realize;
    dc->vmsd = &vmstate_uart;
    device_class_set_legacy_reset(dc, uart_reset);
}

static const TypeInfo am335x_uart_types[] = {
    {
        .name = TYPE_AM335X_UART,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xUartState),
        .instance_init = uart_init,
        .class_init = uart_class_init,
    },
};

DEFINE_TYPES(am335x_uart_types)
