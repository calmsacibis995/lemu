/*
 * TI AM335x general-purpose timers (DMTimer)
 *
 * A 32-bit counter that counts up and can reload itself when it
 * overflows. There are two kinds: DMTimer 0 and 2 to 7, and DMTimer 1,
 * the "1 ms" timer of the OMAP3, which can also change the length of its
 * period now and then, so that ticks of the 32 kHz clock give exactly one
 * millisecond on average.
 * See the AM335x Technical Reference Manual (SPRUH73), chapter 20.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"

/* The registers, named as in the manual. */
enum {
    R_TIDR, R_TIOCP_CFG, R_TISTAT, R_IRQ_EOI, R_IRQRAW, R_IRQSTATUS,
    R_IRQSET, R_IRQCLR, R_TWER, R_TCLR, R_TCRR, R_TLDR, R_TTGR, R_TWPS,
    R_TMAR, R_TCAR1, R_TSICR, R_TCAR2, R_TPIR, R_TNIR, R_TCVR, R_TOCR,
    R_TOWR, R_NONE,
};

static const uint8_t timer_map[0x60 / 4] = {
    [0 ... 0x60 / 4 - 1] = R_NONE,
    [0x00 / 4] = R_TIDR,
    [0x10 / 4] = R_TIOCP_CFG,
    [0x20 / 4] = R_IRQ_EOI,
    [0x24 / 4] = R_IRQRAW,
    [0x28 / 4] = R_IRQSTATUS,
    [0x2c / 4] = R_IRQSET,
    [0x30 / 4] = R_IRQCLR,
    [0x34 / 4] = R_TWER,
    [0x38 / 4] = R_TCLR,
    [0x3c / 4] = R_TCRR,
    [0x40 / 4] = R_TLDR,
    [0x44 / 4] = R_TTGR,
    [0x48 / 4] = R_TWPS,
    [0x4c / 4] = R_TMAR,
    [0x50 / 4] = R_TCAR1,
    [0x54 / 4] = R_TSICR,
    [0x58 / 4] = R_TCAR2,
};

static const uint8_t timer_1ms_map[0x60 / 4] = {
    [0 ... 0x60 / 4 - 1] = R_NONE,
    [0x00 / 4] = R_TIDR,
    [0x10 / 4] = R_TIOCP_CFG,
    [0x14 / 4] = R_TISTAT,
    [0x18 / 4] = R_IRQSTATUS,
    [0x1c / 4] = R_IRQSET,          /* TIER: a plain register here */
    [0x20 / 4] = R_TWER,
    [0x24 / 4] = R_TCLR,
    [0x28 / 4] = R_TCRR,
    [0x2c / 4] = R_TLDR,
    [0x30 / 4] = R_TTGR,
    [0x34 / 4] = R_TWPS,
    [0x38 / 4] = R_TMAR,
    [0x3c / 4] = R_TCAR1,
    [0x40 / 4] = R_TSICR,
    [0x44 / 4] = R_TCAR2,
    [0x48 / 4] = R_TPIR,
    [0x4c / 4] = R_TNIR,
    [0x50 / 4] = R_TCVR,
    [0x54 / 4] = R_TOCR,
    [0x58 / 4] = R_TOWR,
};

#define TCLR_ST             0x01    /* run */
#define TCLR_AR             0x02    /* reload after an overflow */
#define TCLR_PRE            0x20    /* use the prescaler */
#define TCLR_CE             0x40    /* compare with TMAR */

#define IRQ_MAT             0x01
#define IRQ_OVF             0x02

OBJECT_DECLARE_SIMPLE_TYPE(AM335xTimerState, AM335X_TIMER)

struct AM335xTimerState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    Clock *clk;
    QEMUTimer *event;
    bool is_1ms;
    const uint8_t *map;

    uint32_t hz;                    /* of the input clock */
    int64_t base_ns;                /* when the counter was ... */
    uint32_t base_count;            /* ... at this value */

    uint32_t tiocp_cfg;
    uint32_t irqstatus;
    uint32_t irqenable;
    uint32_t twer;
    uint32_t tclr;
    uint32_t tldr;
    uint32_t tmar;
    uint32_t tsicr;
    uint32_t tpir;
    uint32_t tnir;
    uint32_t tcvr;
    uint32_t tocr;
    uint32_t towr;
};

static void timer_update_irq(AM335xTimerState *s)
{
    qemu_set_irq(s->irq, s->irqstatus & s->irqenable);
}

static uint32_t timer_rate(AM335xTimerState *s)
{
    if (s->tclr & TCLR_PRE) {
        return s->hz >> (extract32(s->tclr, 2, 3) + 1);
    }
    return s->hz;
}

static bool timer_running(AM335xTimerState *s)
{
    return (s->tclr & TCLR_ST) && timer_rate(s);
}

static uint32_t timer_count(AM335xTimerState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (!timer_running(s)) {
        return s->base_count;
    }
    return s->base_count + muldiv64(now - s->base_ns, timer_rate(s),
                                    NANOSECONDS_PER_SECOND);
}

/* Count on from this value, from now. */
static void timer_rebase(AM335xTimerState *s, uint32_t count)
{
    s->base_count = count;
    s->base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

/* Steps from the base to the next event: an overflow, or a match. */
static uint64_t timer_steps_to_event(AM335xTimerState *s, bool *match)
{
    uint64_t overflow = (1ULL << 32) - s->base_count;
    uint32_t steps = s->tmar - s->base_count;

    *match = (s->tclr & TCLR_CE) && steps && steps < overflow;
    return *match ? steps : overflow;
}

static int64_t timer_when(AM335xTimerState *s, uint64_t steps)
{
    return s->base_ns + muldiv64_round_up(steps, NANOSECONDS_PER_SECOND,
                                          timer_rate(s));
}

/* The value to start again with after an overflow. */
static uint32_t timer_reload(AM335xTimerState *s)
{
    if (!s->is_1ms || (!s->tpir && !s->tnir)) {
        return s->tldr;
    }
    /* the 1 ms timer: TCVR adds up the error, and says which period is next */
    if ((int32_t)s->tcvr < 0) {
        s->tcvr += s->tpir;
        return s->tldr - 1;         /* one step longer */
    }
    s->tcvr += s->tnir;
    return s->tldr;
}

/* Work through the overflows and matches up to now. */
static void timer_sync(AM335xTimerState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    while (timer_running(s)) {
        bool match;
        int64_t when = timer_when(s, timer_steps_to_event(s, &match));

        if (now < when) {
            break;
        }
        s->base_ns = when;
        if (match) {
            s->irqstatus |= IRQ_MAT;
            s->base_count = s->tmar;
            continue;
        }
        s->irqstatus |= IRQ_OVF;
        if (s->tclr & TCLR_AR) {
            s->base_count = timer_reload(s);
        } else {
            s->base_count = 0;
            s->tclr &= ~TCLR_ST;
        }
    }
}

/* Set the alarm for the next overflow or match. */
static void timer_arm(AM335xTimerState *s)
{
    bool match;

    timer_update_irq(s);
    if (timer_running(s)) {
        timer_mod(s->event, timer_when(s, timer_steps_to_event(s, &match)));
    } else {
        timer_del(s->event);
    }
}

static void timer_event(void *opaque)
{
    AM335xTimerState *s = opaque;

    timer_sync(s);
    timer_arm(s);
}

static void timer_clk_update(void *opaque, ClockEvent event)
{
    AM335xTimerState *s = opaque;

    timer_sync(s);
    timer_rebase(s, timer_count(s));
    s->hz = clock_get_hz(s->clk);
    timer_arm(s);
}

static uint64_t timer_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xTimerState *s = opaque;
    int reg = offset < 0x60 ? s->map[offset / 4] : R_NONE;

    switch (reg) {
    case R_TIDR:
        return s->is_1ms ? 0x15 : 0x4fff1301;
    case R_TIOCP_CFG:
        return s->tiocp_cfg;
    case R_TISTAT:
        return 1;                   /* reset done */
    case R_IRQRAW:
        timer_sync(s);
        return s->irqstatus;
    case R_IRQSTATUS:
        timer_sync(s);
        return s->is_1ms ? s->irqstatus : s->irqstatus & s->irqenable;
    case R_IRQSET:
    case R_IRQCLR:
        return s->irqenable;
    case R_TWER:
        return s->twer;
    case R_TCLR:
        timer_sync(s);
        return s->tclr;
    case R_TCRR:
        timer_sync(s);
        return timer_count(s);
    case R_TLDR:
        return s->tldr;
    case R_TTGR:
        return 0xffffffff;
    case R_TMAR:
        return s->tmar;
    case R_TSICR:
        return s->tsicr;
    case R_TPIR:
        return s->tpir;
    case R_TNIR:
        return s->tnir;
    case R_TCVR:
        timer_sync(s);
        return s->tcvr;
    case R_TOCR:
        return s->tocr;
    case R_TOWR:
        return s->towr;
    case R_IRQ_EOI:
    case R_TWPS:                    /* no write is ever waiting */
    case R_TCAR1:
    case R_TCAR2:
        return 0;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void timer_reset(DeviceState *dev)
{
    AM335xTimerState *s = AM335X_TIMER(dev);

    timer_rebase(s, 0);
    s->tiocp_cfg = 0;
    s->irqstatus = 0;
    s->irqenable = 0;
    s->twer = 0;
    s->tclr = 0;
    s->tldr = 0;
    s->tmar = 0;
    s->tsicr = 0;
    s->tpir = 0;
    s->tnir = 0;
    s->tcvr = 0;
    s->tocr = 0;
    s->towr = 0;
    timer_arm(s);
}

static void timer_write(void *opaque, hwaddr offset, uint64_t value,
                        unsigned size)
{
    AM335xTimerState *s = opaque;
    int reg = offset < 0x60 ? s->map[offset / 4] : R_NONE;

    timer_sync(s);
    switch (reg) {
    case R_TIOCP_CFG:
        if (value & (s->is_1ms ? 2 : 1)) {
            timer_reset(DEVICE(s));
        }
        s->tiocp_cfg = value & ~3;
        break;
    case R_IRQRAW:
        s->irqstatus |= value & 7;
        break;
    case R_IRQSTATUS:
        s->irqstatus &= ~value;
        break;
    case R_IRQSET:
        s->irqenable = (s->is_1ms ? 0 : s->irqenable) | (value & 7);
        break;
    case R_IRQCLR:
        s->irqenable &= ~value;
        break;
    case R_TWER:
        s->twer = value & 7;
        break;
    case R_TCLR:
        timer_rebase(s, timer_count(s));
        s->tclr = value & 0x7fff;
        break;
    case R_TCRR:
        timer_rebase(s, value);
        break;
    case R_TLDR:
        s->tldr = value;
        break;
    case R_TTGR:
        timer_rebase(s, s->tldr);
        break;
    case R_TMAR:
        s->tmar = value;
        break;
    case R_TSICR:
        if (!s->is_1ms && (value & 2)) {
            timer_reset(DEVICE(s));
        }
        s->tsicr = value & 0xc;
        break;
    case R_TPIR:
        s->tpir = value;
        break;
    case R_TNIR:
        s->tnir = value;
        break;
    case R_TCVR:
        s->tcvr = value;
        break;
    case R_TOCR:
        s->tocr = value;
        break;
    case R_TOWR:
        s->towr = value;
        break;
    case R_IRQ_EOI:
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
    timer_arm(s);
}

static const MemoryRegionOps timer_ops = {
    .read = timer_read,
    .write = timer_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static const VMStateDescription vmstate_timer = {
    .name = TYPE_AM335X_TIMER,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clk, AM335xTimerState),
        VMSTATE_TIMER_PTR(event, AM335xTimerState),
        VMSTATE_UINT32(hz, AM335xTimerState),
        VMSTATE_INT64(base_ns, AM335xTimerState),
        VMSTATE_UINT32(base_count, AM335xTimerState),
        VMSTATE_UINT32(tiocp_cfg, AM335xTimerState),
        VMSTATE_UINT32(irqstatus, AM335xTimerState),
        VMSTATE_UINT32(irqenable, AM335xTimerState),
        VMSTATE_UINT32(twer, AM335xTimerState),
        VMSTATE_UINT32(tclr, AM335xTimerState),
        VMSTATE_UINT32(tldr, AM335xTimerState),
        VMSTATE_UINT32(tmar, AM335xTimerState),
        VMSTATE_UINT32(tsicr, AM335xTimerState),
        VMSTATE_UINT32(tpir, AM335xTimerState),
        VMSTATE_UINT32(tnir, AM335xTimerState),
        VMSTATE_UINT32(tcvr, AM335xTimerState),
        VMSTATE_UINT32(tocr, AM335xTimerState),
        VMSTATE_UINT32(towr, AM335xTimerState),
        VMSTATE_END_OF_LIST()
    }
};

static void timer_instance_init(Object *obj)
{
    AM335xTimerState *s = AM335X_TIMER(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    s->map = timer_map;
    s->event = timer_new_ns(QEMU_CLOCK_VIRTUAL, timer_event, s);
    s->clk = qdev_init_clock_in(DEVICE(obj), "clk", timer_clk_update, s,
                                ClockUpdate);
    memory_region_init_io(&s->iomem, obj, &timer_ops, s, TYPE_AM335X_TIMER,
                          0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
}

static void timer_1ms_instance_init(Object *obj)
{
    AM335xTimerState *s = AM335X_TIMER(obj);

    s->is_1ms = true;
    s->map = timer_1ms_map;
}

static void timer_instance_finalize(Object *obj)
{
    timer_free(AM335X_TIMER(obj)->event);
}

static void timer_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x timer";
    dc->vmsd = &vmstate_timer;
    device_class_set_legacy_reset(dc, timer_reset);
}

static const TypeInfo am335x_timer_types[] = {
    {
        .name = TYPE_AM335X_TIMER,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xTimerState),
        .instance_init = timer_instance_init,
        .instance_finalize = timer_instance_finalize,
        .class_init = timer_class_init,
    },
    {
        .name = TYPE_AM335X_TIMER_1MS,
        .parent = TYPE_AM335X_TIMER,
        .instance_init = timer_1ms_instance_init,
    },
};

DEFINE_TYPES(am335x_timer_types)
