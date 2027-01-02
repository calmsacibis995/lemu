/*
 * Motorola MC68230 parallel interface/timer (PI/T)
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Three 8-bit ports with handshake pins, and a 24-bit timer.  The board
 * decodes the registers and calls mc68230_read and mc68230_write; what is
 * wired to the ports is in MC68230Ops.
 *
 * Modelled: bit I/O on all ports (mode 0, submode 1X), with H2 as an edge
 * input that can interrupt; mode 2, port B as a bidirectional bus with
 * interlocked handshake; the timer on the clock input with its prescaler, as
 * a periodic interrupt.  Interrupts are autovectored: the acknowledge pins
 * and the vector registers are only stored.
 *
 * Reference: Motorola MC68230 data sheet (ADI-860).
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/mc68230.h"
#include "migration/vmstate.h"
#include "trace.h"

enum {
    R_PGCR, R_PSRR, R_PADDR, R_PBDDR, R_PCDDR, R_PIVR, R_PACR, R_PBCR,
    R_PADR, R_PBDR, R_PAAR, R_PBAR, R_PCDR, R_PSR,
    R_TCR = 0x10, R_TIVR, R_CPRH = 0x13, R_CPRM, R_CPRL,
    R_CNTRH = 0x17, R_CNTRM, R_CNTRL, R_TSR,
};

#define PGCR_MODE           0xc0
#define PGCR_MODE_2         0x80
#define PGCR_H34_ENABLE     0x20
#define PGCR_H12_ENABLE     0x10
#define PGCR_H2_SENSE       0x02

#define PSRR_PIRQ           0x08    /* PC5 is the interrupt request */

#define PACR_H2_INT         0x04
#define PACR_H1_INT         0x02
#define PBCR_H4_INT         0x04
#define PBCR_H3_INT         0x02

#define PSR_H1S             0x01
#define PSR_H2S             0x02
#define PSR_H3S             0x04
#define PSR_H4S             0x08
#define PSR_H2_LEVEL        0x20

#define TCR_IRQ_MODE        0xa0    /* PC3/TOUT is the interrupt request */
#define TCR_ROLL_OVER       0x10    /* no reload from the preload registers */
#define TCR_CLOCK           0x06
#define TCR_ENABLE          0x01

#define TIMER_MASK          0xffffff
#define PRESCALER           32

static bool mc68230_mode2(MC68230State *s)
{
    return (s->pgcr & PGCR_MODE) == PGCR_MODE_2;
}

/* -------- the ports -------- */

static uint8_t mc68230_psr(MC68230State *s)
{
    uint8_t psr = s->edges;

    if (s->h2) {
        psr |= PSR_H2_LEVEL;
    }
    if (mc68230_mode2(s) && s->ops) {
        if ((s->pgcr & PGCR_H12_ENABLE) && s->ops->can_put &&
            s->ops->can_put(s->opaque)) {
            psr |= PSR_H1S;
        }
        if ((s->pgcr & PGCR_H34_ENABLE) && s->ops->can_get &&
            s->ops->can_get(s->opaque)) {
            psr |= PSR_H3S;
        }
    }
    return psr;
}

static void mc68230_update_irq(MC68230State *s)
{
    uint8_t psr = mc68230_psr(s);

    qemu_set_irq(s->port_irq, (s->psrr & PSRR_PIRQ) &&
                 (((psr & PSR_H1S) && (s->pacr & PACR_H1_INT)) ||
                  ((psr & PSR_H2S) && (s->pacr & PACR_H2_INT)) ||
                  ((psr & PSR_H3S) && (s->pbcr & PBCR_H3_INT)) ||
                  ((psr & PSR_H4S) && (s->pbcr & PBCR_H4_INT))));
    qemu_set_irq(s->timer_irq, s->zero_detect &&
                 (s->tcr & TCR_IRQ_MODE) == TCR_IRQ_MODE);
}

static void mc68230_drive(MC68230State *s, int port)
{
    if (s->ops && s->ops->drive) {
        s->ops->drive(s->opaque, port, s->data[port] | ~s->ddr[port]);
    }
}

static uint8_t mc68230_port_read(MC68230State *s, int port)
{
    uint8_t pins = s->ops && s->ops->pins ? s->ops->pins(s->opaque, port)
                                          : 0xff;

    return (s->data[port] & s->ddr[port]) | (pins & ~s->ddr[port]);
}

static bool mc68230_h2_asserted(MC68230State *s)
{
    return s->h2 == !!(s->pgcr & PGCR_H2_SENSE);
}

void mc68230_set_h2(MC68230State *s, bool level)
{
    if (level == s->h2) {
        return;
    }
    s->h2 = level;
    if ((s->pgcr & PGCR_H12_ENABLE) && !mc68230_mode2(s) &&
        mc68230_h2_asserted(s)) {
        s->edges |= PSR_H2S;
        mc68230_update_irq(s);
    }
}

static void mc68230_set_pgcr(MC68230State *s, uint8_t val)
{
    uint8_t old = s->pgcr;

    s->pgcr = val;
    if (!(val & PGCR_H12_ENABLE)) {
        s->edges &= ~(PSR_H1S | PSR_H2S);
    } else if (!(old & PGCR_H12_ENABLE) && !mc68230_mode2(s) &&
               mc68230_h2_asserted(s)) {
        /*
         * A guest enables the pins and then expects an edge from a device
         * that takes its time.  The models answer at once, so the edge has
         * been there already: do not lose it.
         */
        s->edges |= PSR_H2S;
    }
    if (!(val & PGCR_H34_ENABLE)) {
        s->edges &= ~(PSR_H3S | PSR_H4S);
    }
}

/* -------- the timer -------- */

static uint32_t mc68230_tick_hz(MC68230State *s)
{
    return s->clock_hz / PRESCALER;
}

static bool mc68230_timer_runs(MC68230State *s)
{
    return (s->tcr & TCR_ENABLE) && !(s->tcr & TCR_CLOCK);
}

/* From the preload value down to 0, and one more tick to load it again */
static int64_t mc68230_period(MC68230State *s)
{
    return (int64_t)(s->tcr & TCR_ROLL_OVER ? TIMER_MASK : s->preload) + 1;
}

static uint32_t mc68230_count(MC68230State *s)
{
    int64_t ticks;

    if (!mc68230_timer_runs(s)) {
        return s->count;
    }
    ticks = muldiv64(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->start,
                     mc68230_tick_hz(s), NANOSECONDS_PER_SECOND);
    return (s->preload - ticks % mc68230_period(s)) & TIMER_MASK;
}

static void mc68230_timer_arm(MC68230State *s)
{
    timer_mod(s->timer, s->start +
              muldiv64(MAX(s->preload, 1), NANOSECONDS_PER_SECOND,
                       mc68230_tick_hz(s)));
}

static void mc68230_timer_zero(void *opaque)
{
    MC68230State *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t period = MAX(muldiv64(mc68230_period(s), NANOSECONDS_PER_SECOND,
                                  mc68230_tick_hz(s)), SCALE_US);

    s->zero_detect = true;
    /* a host that was away: go on from now, no burst of interrupts */
    s->start += period * MAX((now - s->start) / period, 1);
    mc68230_timer_arm(s);
    mc68230_update_irq(s);
}

static void mc68230_set_tcr(MC68230State *s, uint8_t val)
{
    bool ran = mc68230_timer_runs(s);

    s->count = mc68230_count(s);
    s->tcr = val;
    if ((val & TCR_ENABLE) && (val & TCR_CLOCK)) {
        qemu_log_mask(LOG_UNIMP, "mc68230: timer clocked from TIN\n");
    }
    if (!(val & TCR_ENABLE)) {
        s->zero_detect = false;
        timer_del(s->timer);
    } else if (!ran && mc68230_timer_runs(s)) {
        s->start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        mc68230_timer_arm(s);
    }
}

/* -------- the registers -------- */

uint8_t mc68230_read(MC68230State *s, unsigned reg)
{
    uint8_t val = 0;

    reg &= 0x1f;
    switch (reg) {
    case R_PGCR:
        val = s->pgcr;
        break;
    case R_PSRR:
        val = s->psrr;
        break;
    case R_PADDR: case R_PBDDR: case R_PCDDR:
        val = s->ddr[reg - R_PADDR];
        break;
    case R_PIVR:
        val = s->pivr;
        break;
    case R_PACR:
        val = s->pacr;
        break;
    case R_PBCR:
        val = s->pbcr;
        break;
    case R_PBDR:
        if (mc68230_mode2(s) && s->ops && s->ops->get) {
            val = s->ops->get(s->opaque);
            mc68230_update_irq(s);
            break;
        }
        /* fall through */
    case R_PADR:
        val = mc68230_port_read(s, reg - R_PADR);
        break;
    case R_PAAR: case R_PBAR:
        val = s->ops && s->ops->pins ? s->ops->pins(s->opaque, reg - R_PAAR)
                                     : 0xff;
        break;
    case R_PCDR:
        val = mc68230_port_read(s, MC68230_PORT_C);
        break;
    case R_PSR:
        val = mc68230_psr(s);
        break;
    case R_TCR:
        val = s->tcr;
        break;
    case R_TIVR:
        val = s->tivr;
        break;
    case R_CPRH: case R_CPRM: case R_CPRL:
        val = s->preload >> 8 * (R_CPRL - reg);
        break;
    case R_CNTRH: case R_CNTRM: case R_CNTRL:
        val = mc68230_count(s) >> 8 * (R_CNTRL - reg);
        break;
    case R_TSR:
        val = s->zero_detect;
        break;
    default:
        break;
    }
    trace_mc68230_read(reg, val);
    return val;
}

void mc68230_write(MC68230State *s, unsigned reg, uint8_t val)
{
    reg &= 0x1f;
    trace_mc68230_write(reg, val);
    switch (reg) {
    case R_PGCR:
        mc68230_set_pgcr(s, val);
        break;
    case R_PSRR:
        s->psrr = val;
        break;
    case R_PADDR: case R_PBDDR: case R_PCDDR:
        s->ddr[reg - R_PADDR] = val;
        mc68230_drive(s, reg - R_PADDR);
        break;
    case R_PIVR:
        s->pivr = val;
        break;
    case R_PACR:
        s->pacr = val;
        break;
    case R_PBCR:
        s->pbcr = val;
        break;
    case R_PBDR:
        if (mc68230_mode2(s) && s->ops && s->ops->put) {
            s->ops->put(s->opaque, val);
            break;
        }
        /* fall through */
    case R_PADR:
        s->data[reg - R_PADR] = val;
        mc68230_drive(s, reg - R_PADR);
        break;
    case R_PCDR:
        s->data[MC68230_PORT_C] = val;
        mc68230_drive(s, MC68230_PORT_C);
        break;
    case R_PSR:
        s->edges &= ~val;
        break;
    case R_TCR:
        mc68230_set_tcr(s, val);
        break;
    case R_TIVR:
        s->tivr = val;
        break;
    case R_CPRH: case R_CPRM: case R_CPRL:
        s->preload = deposit32(s->preload, 8 * (R_CPRL - reg), 8, val);
        break;
    case R_TSR:
        if (val & 1) {
            s->zero_detect = false;
        }
        break;
    default:
        break;
    }
    mc68230_update_irq(s);
}

void mc68230_connect(MC68230State *s, const MC68230Ops *ops, void *opaque)
{
    s->ops = ops;
    s->opaque = opaque;
}

static void mc68230_reset(DeviceState *dev)
{
    MC68230State *s = MC68230(dev);

    s->pgcr = s->psrr = s->pacr = s->pbcr = 0;
    s->pivr = s->tivr = 0x0f;
    memset(s->ddr, 0, sizeof(s->ddr));
    memset(s->data, 0, sizeof(s->data));
    s->edges = 0;
    s->tcr = 0;
    s->preload = s->count = TIMER_MASK;
    s->zero_detect = false;
    timer_del(s->timer);
    for (int i = 0; i < MC68230_PORTS; i++) {
        mc68230_drive(s, i);
    }
    mc68230_update_irq(s);
}

static void mc68230_realize(DeviceState *dev, Error **errp)
{
    MC68230State *s = MC68230(dev);

    if (s->clock_hz < PRESCALER) {
        error_setg(errp, "mc68230: clock-hz is too low");
        return;
    }
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mc68230_timer_zero, s);
}

static void mc68230_init(Object *obj)
{
    MC68230State *s = MC68230(obj);

    s->h2 = true;
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->port_irq);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->timer_irq);
}

static const VMStateDescription vmstate_mc68230 = {
    .name = TYPE_MC68230,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(pgcr, MC68230State),
        VMSTATE_UINT8(psrr, MC68230State),
        VMSTATE_UINT8(pivr, MC68230State),
        VMSTATE_UINT8(pacr, MC68230State),
        VMSTATE_UINT8(pbcr, MC68230State),
        VMSTATE_UINT8_ARRAY(ddr, MC68230State, MC68230_PORTS),
        VMSTATE_UINT8_ARRAY(data, MC68230State, MC68230_PORTS),
        VMSTATE_UINT8(edges, MC68230State),
        VMSTATE_BOOL(h2, MC68230State),
        VMSTATE_UINT8(tcr, MC68230State),
        VMSTATE_UINT8(tivr, MC68230State),
        VMSTATE_UINT32(preload, MC68230State),
        VMSTATE_UINT32(count, MC68230State),
        VMSTATE_INT64(start, MC68230State),
        VMSTATE_BOOL(zero_detect, MC68230State),
        VMSTATE_TIMER_PTR(timer, MC68230State),
        VMSTATE_END_OF_LIST()
    }
};

static const Property mc68230_properties[] = {
    DEFINE_PROP_UINT32("clock-hz", MC68230State, clock_hz, 8000000),
};

static void mc68230_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = mc68230_realize;
    dc->vmsd = &vmstate_mc68230;
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, mc68230_reset);
    device_class_set_props(dc, mc68230_properties);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

static const TypeInfo mc68230_types[] = {
    {
        .name = TYPE_MC68230,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(MC68230State),
        .instance_init = mc68230_init,
        .class_init = mc68230_class_init,
    },
};

DEFINE_TYPES(mc68230_types)
