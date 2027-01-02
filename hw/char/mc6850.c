/*
 * Motorola MC6850 asynchronous communications interface adapter (ACIA)
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The board decodes the two registers and calls mc6850_read and
 * mc6850_write.  The bit rate comes from outside of the chip and the model
 * does not know it: a character takes 100 us to send, and characters come in
 * at the rate of 9600 baud at most, so that a guest can keep up with text
 * that is pasted in.
 *
 * Reference: Motorola MC6850 data sheet (DS9493).
 */

#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/char/mc6850.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "migration/vmstate.h"

#define TX_CHAR_NS      (100 * SCALE_US)
#define RX_CHAR_NS      (1040 * SCALE_US)

#define CR_DIVIDE       0x03
#define CR_MASTER_RESET 0x03
#define CR_TX_CONTROL   0x60
#define CR_TX_IE        0x20
#define CR_RX_IE        0x80

#define SR_RDRF         0x01
#define SR_TDRE         0x02
#define SR_DCD          0x04
#define SR_CTS          0x08
#define SR_FE           0x10
#define SR_IRQ          0x80

static bool mc6850_in_reset(MC6850State *s)
{
    return (s->control & CR_DIVIDE) == CR_MASTER_RESET;
}

static uint8_t mc6850_status(MC6850State *s)
{
    uint8_t status = 0;

    if (mc6850_in_reset(s)) {
        return 0;
    }
    if (s->rx_full) {
        status |= SR_RDRF;
        if (s->rx_break) {
            status |= SR_FE;
        }
    }
    if (!s->tx_full) {
        status |= SR_TDRE;
    }
    if (((status & SR_RDRF) && (s->control & CR_RX_IE)) ||
        ((status & SR_TDRE) && (s->control & CR_TX_CONTROL) == CR_TX_IE)) {
        status |= SR_IRQ;
    }
    return status;
}

static void mc6850_update_irq(MC6850State *s)
{
    qemu_set_irq(s->irq, !!(mc6850_status(s) & SR_IRQ));
}

static void mc6850_tx_done(void *opaque)
{
    MC6850State *s = opaque;

    qemu_chr_fe_write_all(&s->chr, &s->tx_data, 1);
    s->tx_full = false;
    mc6850_update_irq(s);
}

static int mc6850_can_receive(void *opaque)
{
    MC6850State *s = opaque;

    return !s->rx_full && !mc6850_in_reset(s) && !timer_pending(s->rx_timer);
}

static void mc6850_rx_push(MC6850State *s, uint8_t val, bool is_break)
{
    s->rx_data = val;
    s->rx_break = is_break;
    s->rx_full = true;
    mc6850_update_irq(s);
}

static void mc6850_receive(void *opaque, const uint8_t *buf, int size)
{
    MC6850State *s = opaque;

    timer_mod(s->rx_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + RX_CHAR_NS);
    mc6850_rx_push(s, buf[0], false);
}

static void mc6850_event(void *opaque, QEMUChrEvent event)
{
    if (event == CHR_EVENT_BREAK) {
        mc6850_rx_push(opaque, 0, true);
    }
}

static void mc6850_rx_next(void *opaque)
{
    MC6850State *s = opaque;

    qemu_chr_fe_accept_input(&s->chr);
}

uint8_t mc6850_read(MC6850State *s, unsigned reg)
{
    if (!(reg & 1)) {
        return mc6850_status(s);
    }
    s->rx_full = false;
    mc6850_update_irq(s);
    qemu_chr_fe_accept_input(&s->chr);
    return s->rx_data;
}

void mc6850_write(MC6850State *s, unsigned reg, uint8_t val)
{
    if (reg & 1) {
        if (s->tx_full) {
            /* the register had a character: send it first */
            timer_del(s->tx_timer);
            qemu_chr_fe_write_all(&s->chr, &s->tx_data, 1);
        }
        s->tx_data = val;
        s->tx_full = true;
        timer_mod(s->tx_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + TX_CHAR_NS);
    } else {
        s->control = val;
        if (mc6850_in_reset(s)) {
            s->rx_full = false;
            s->tx_full = false;
            timer_del(s->tx_timer);
        } else {
            qemu_chr_fe_accept_input(&s->chr);
        }
    }
    mc6850_update_irq(s);
}

static void mc6850_reset(DeviceState *dev)
{
    MC6850State *s = MC6850(dev);

    /* the chip has no reset pin: it waits for the master reset */
    s->control = CR_MASTER_RESET;
    s->rx_full = s->tx_full = false;
    timer_del(s->tx_timer);
    timer_del(s->rx_timer);
    mc6850_update_irq(s);
}

static void mc6850_realize(DeviceState *dev, Error **errp)
{
    MC6850State *s = MC6850(dev);

    s->tx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mc6850_tx_done, s);
    s->rx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mc6850_rx_next, s);
    qemu_chr_fe_set_handlers(&s->chr, mc6850_can_receive, mc6850_receive,
                             mc6850_event, NULL, s, NULL, true);
}

static void mc6850_init(Object *obj)
{
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &MC6850(obj)->irq);
}

static const VMStateDescription vmstate_mc6850 = {
    .name = TYPE_MC6850,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(control, MC6850State),
        VMSTATE_UINT8(rx_data, MC6850State),
        VMSTATE_UINT8(tx_data, MC6850State),
        VMSTATE_BOOL(rx_full, MC6850State),
        VMSTATE_BOOL(rx_break, MC6850State),
        VMSTATE_BOOL(tx_full, MC6850State),
        VMSTATE_TIMER_PTR(tx_timer, MC6850State),
        VMSTATE_TIMER_PTR(rx_timer, MC6850State),
        VMSTATE_END_OF_LIST()
    }
};

static const Property mc6850_properties[] = {
    DEFINE_PROP_CHR("chardev", MC6850State, chr),
};

static void mc6850_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = mc6850_realize;
    dc->vmsd = &vmstate_mc6850;
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, mc6850_reset);
    device_class_set_props(dc, mc6850_properties);
    set_bit(DEVICE_CATEGORY_INPUT, dc->categories);
}

static const TypeInfo mc6850_types[] = {
    {
        .name = TYPE_MC6850,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(MC6850State),
        .instance_init = mc6850_init,
        .class_init = mc6850_class_init,
    },
};

DEFINE_TYPES(mc6850_types)
