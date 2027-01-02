/*
 * TI AM335x interrupt controller (INTC)
 *
 * 128 level-sensitive inputs in four banks of 32, each with a priority and
 * a choice of IRQ or FIQ. The same block is in the OMAP3.
 * See the AM335x Technical Reference Manual (SPRUH73), chapter 6.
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

#define INTC_BANKS          (AM335X_NUM_IRQS / 32)

#define INTC_REVISION       0x00
#define INTC_SYSCONFIG      0x10
#define INTC_SYSSTATUS      0x14
#define INTC_SIR_IRQ        0x40
#define INTC_SIR_FIQ        0x44
#define INTC_CONTROL        0x48
#define INTC_PROTECTION     0x4c
#define INTC_IDLE           0x50
#define INTC_IRQ_PRIORITY   0x60
#define INTC_FIQ_PRIORITY   0x64
#define INTC_THRESHOLD      0x68
#define INTC_BANK           0x80    /* four times 0x20 bytes */
#define INTC_ILR            0x100

#define BANK_ITR            0x00
#define BANK_MIR            0x04
#define BANK_MIR_CLEAR      0x08
#define BANK_MIR_SET        0x0c
#define BANK_ISR_SET        0x10
#define BANK_ISR_CLEAR      0x14
#define BANK_PENDING_IRQ    0x18
#define BANK_PENDING_FIQ    0x1c

#define SIR_SPURIOUS        0xffffff80

OBJECT_DECLARE_SIMPLE_TYPE(AM335xIntcState, AM335X_INTC)

struct AM335xIntcState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq out[2];                /* IRQ, FIQ */

    uint32_t level[INTC_BANKS];     /* the input lines */
    uint32_t soft[INTC_BANKS];      /* interrupts set by software */
    uint32_t mir[INTC_BANKS];       /* 1: masked */
    uint8_t ilr[AM335X_NUM_IRQS];   /* priority << 2 | FIQ */
    uint32_t threshold;
    uint32_t sysconfig;
    uint32_t protection;
    uint32_t idle;
};

static uint32_t intc_pending(AM335xIntcState *s, int bank, bool fiq)
{
    uint32_t pending = (s->level[bank] | s->soft[bank]) & ~s->mir[bank];
    uint32_t rest = pending;

    while (rest) {
        int bit = ctz32(rest);

        rest &= rest - 1;
        if ((s->ilr[bank * 32 + bit] & 1) != fiq) {
            pending &= ~(1u << bit);
        }
    }
    return pending;
}

/* The line to serve next: the lowest priority number wins. -1: none. */
static int intc_best(AM335xIntcState *s, bool fiq)
{
    int best = -1;
    int best_prio = s->threshold == 0xff ? 64 : s->threshold & 0x3f;

    for (int bank = 0; bank < INTC_BANKS; bank++) {
        uint32_t pending = intc_pending(s, bank, fiq);

        while (pending) {
            int n = bank * 32 + ctz32(pending);

            pending &= pending - 1;
            if (s->ilr[n] >> 2 < best_prio) {
                best_prio = s->ilr[n] >> 2;
                best = n;
            }
        }
    }
    return best;
}

static void intc_update(AM335xIntcState *s)
{
    qemu_set_irq(s->out[0], intc_best(s, false) >= 0);
    qemu_set_irq(s->out[1], intc_best(s, true) >= 0);
}

static void intc_set_irq(void *opaque, int n, int level)
{
    AM335xIntcState *s = opaque;

    s->level[n / 32] = deposit32(s->level[n / 32], n % 32, 1, !!level);
    intc_update(s);
}

static uint64_t intc_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xIntcState *s = opaque;
    int n;

    if (offset >= INTC_BANK && offset < INTC_BANK + INTC_BANKS * 0x20) {
        int bank = (offset - INTC_BANK) / 0x20;

        switch (offset & 0x1f) {
        case BANK_ITR:
            return s->level[bank] | s->soft[bank];
        case BANK_MIR:
            return s->mir[bank];
        case BANK_ISR_SET:
            return s->soft[bank];
        case BANK_PENDING_IRQ:
            return intc_pending(s, bank, false);
        case BANK_PENDING_FIQ:
            return intc_pending(s, bank, true);
        default:
            return 0;
        }
    }
    if (offset >= INTC_ILR && offset < INTC_ILR + AM335X_NUM_IRQS * 4) {
        return s->ilr[(offset - INTC_ILR) / 4];
    }

    switch (offset) {
    case INTC_REVISION:
        return 0x50;
    case INTC_SYSCONFIG:
        return s->sysconfig;
    case INTC_SYSSTATUS:
        return 1;                   /* reset done */
    case INTC_SIR_IRQ:
    case INTC_SIR_FIQ:
        n = intc_best(s, offset == INTC_SIR_FIQ);
        return n < 0 ? SIR_SPURIOUS : n;
    case INTC_IRQ_PRIORITY:
    case INTC_FIQ_PRIORITY:
        n = intc_best(s, offset == INTC_FIQ_PRIORITY);
        return n < 0 ? 0xffffffc0 : s->ilr[n] >> 2;
    case INTC_CONTROL:
        return 0;
    case INTC_PROTECTION:
        return s->protection;
    case INTC_IDLE:
        return s->idle;
    case INTC_THRESHOLD:
        return s->threshold;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void intc_reset(DeviceState *dev)
{
    AM335xIntcState *s = AM335X_INTC(dev);

    memset(s->soft, 0, sizeof(s->soft));
    memset(s->mir, 0xff, sizeof(s->mir));
    memset(s->ilr, 0, sizeof(s->ilr));
    s->threshold = 0xff;
    s->sysconfig = 0;
    s->protection = 0;
    s->idle = 0;
    intc_update(s);
}

static void intc_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    AM335xIntcState *s = opaque;

    if (offset >= INTC_BANK && offset < INTC_BANK + INTC_BANKS * 0x20) {
        int bank = (offset - INTC_BANK) / 0x20;

        switch (offset & 0x1f) {
        case BANK_MIR:
            s->mir[bank] = value;
            break;
        case BANK_MIR_CLEAR:
            s->mir[bank] &= ~value;
            break;
        case BANK_MIR_SET:
            s->mir[bank] |= value;
            break;
        case BANK_ISR_SET:
            s->soft[bank] |= value;
            break;
        case BANK_ISR_CLEAR:
            s->soft[bank] &= ~value;
            break;
        default:
            qemu_log_mask(LOG_GUEST_ERROR, "%s: read-only register 0x%"
                          HWADDR_PRIx "\n", __func__, offset);
            break;
        }
        intc_update(s);
        return;
    }
    if (offset >= INTC_ILR && offset < INTC_ILR + AM335X_NUM_IRQS * 4) {
        s->ilr[(offset - INTC_ILR) / 4] = value & 0xfd;
        intc_update(s);
        return;
    }

    switch (offset) {
    case INTC_SYSCONFIG:
        if (value & 2) {
            intc_reset(DEVICE(s));
        }
        s->sysconfig = value & 1;
        break;
    case INTC_CONTROL:
        /*
         * New IRQ or FIQ agreement: the sorting starts again. Here it
         * never stops, so there is nothing to do.
         */
        break;
    case INTC_PROTECTION:
        s->protection = value & 1;
        break;
    case INTC_IDLE:
        s->idle = value & 3;
        break;
    case INTC_THRESHOLD:
        s->threshold = value & 0xff;
        intc_update(s);
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
}

static const MemoryRegionOps intc_ops = {
    .read = intc_read,
    .write = intc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static const VMStateDescription vmstate_intc = {
    .name = TYPE_AM335X_INTC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(level, AM335xIntcState, INTC_BANKS),
        VMSTATE_UINT32_ARRAY(soft, AM335xIntcState, INTC_BANKS),
        VMSTATE_UINT32_ARRAY(mir, AM335xIntcState, INTC_BANKS),
        VMSTATE_UINT8_ARRAY(ilr, AM335xIntcState, AM335X_NUM_IRQS),
        VMSTATE_UINT32(threshold, AM335xIntcState),
        VMSTATE_UINT32(sysconfig, AM335xIntcState),
        VMSTATE_UINT32(protection, AM335xIntcState),
        VMSTATE_UINT32(idle, AM335xIntcState),
        VMSTATE_END_OF_LIST()
    }
};

static void intc_init(Object *obj)
{
    AM335xIntcState *s = AM335X_INTC(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &intc_ops, s, TYPE_AM335X_INTC,
                          0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->out[0]);
    sysbus_init_irq(sbd, &s->out[1]);
    qdev_init_gpio_in(DEVICE(obj), intc_set_irq, AM335X_NUM_IRQS);
}

static void intc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x interrupt controller";
    dc->vmsd = &vmstate_intc;
    device_class_set_legacy_reset(dc, intc_reset);
}

static const TypeInfo intc_types[] = {
    {
        .name = TYPE_AM335X_INTC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xIntcState),
        .instance_init = intc_init,
        .class_init = intc_class_init,
    },
};

DEFINE_TYPES(intc_types)
