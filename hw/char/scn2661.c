/*
 * Signetics SCN2661 enhanced programmable communications interface (EPCI)
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Asynchronous mode only.  The board decodes the four registers and calls
 * scn2661_read and scn2661_write.  The bit rate is not modelled: a character
 * takes 100 us to send, and characters come in at the rate of 9600 baud at
 * most, so that a guest can keep up with text that is pasted in.
 *
 * Reference: Signetics SCN2661/SCN68661 data sheet.
 */

#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/char/scn2661.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "migration/vmstate.h"

#define TX_CHAR_NS      (100 * SCALE_US)
#define RX_CHAR_NS      (1040 * SCALE_US)

#define CR_TX_ENABLE    0x01
#define CR_RX_ENABLE    0x04
#define CR_RESET_ERROR  0x10

#define SR_TXRDY        0x01
#define SR_RXRDY        0x02
#define SR_TXEMT        0x04
#define SR_FE           0x20
#define SR_DCD          0x40
#define SR_DSR          0x80

static uint8_t scn2661_status(SCN2661State *s)
{
    uint8_t status = SR_DCD | SR_DSR;       /* a terminal is there */

    if ((s->command & CR_TX_ENABLE) && !s->tx_full) {
        status |= SR_TXRDY | SR_TXEMT;
    }
    if ((s->command & CR_RX_ENABLE) && s->rx_full) {
        status |= SR_RXRDY;
        if (s->rx_break) {
            status |= SR_FE;
        }
    }
    return status;
}

static void scn2661_update_irq(SCN2661State *s)
{
    qemu_set_irq(s->irq, !!(scn2661_status(s) & (SR_TXRDY | SR_RXRDY)));
}

static void scn2661_tx_done(void *opaque)
{
    SCN2661State *s = opaque;

    qemu_chr_fe_write_all(&s->chr, &s->tx_data, 1);
    s->tx_full = false;
    scn2661_update_irq(s);
}

static int scn2661_can_receive(void *opaque)
{
    SCN2661State *s = opaque;

    return (s->command & CR_RX_ENABLE) && !s->rx_full &&
           !timer_pending(s->rx_timer);
}

static void scn2661_rx_push(SCN2661State *s, uint8_t val, bool is_break)
{
    s->rx_data = val;
    s->rx_break = is_break;
    s->rx_full = true;
    scn2661_update_irq(s);
}

static void scn2661_receive(void *opaque, const uint8_t *buf, int size)
{
    SCN2661State *s = opaque;

    timer_mod(s->rx_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + RX_CHAR_NS);
    scn2661_rx_push(s, buf[0], false);
}

static void scn2661_event(void *opaque, QEMUChrEvent event)
{
    SCN2661State *s = opaque;

    if (event == CHR_EVENT_BREAK && (s->command & CR_RX_ENABLE)) {
        scn2661_rx_push(s, 0, true);
    }
}

static void scn2661_rx_next(void *opaque)
{
    SCN2661State *s = opaque;

    qemu_chr_fe_accept_input(&s->chr);
}

uint8_t scn2661_read(SCN2661State *s, unsigned reg)
{
    uint8_t val;

    switch (reg & 3) {
    case 0:
        s->rx_full = false;
        scn2661_update_irq(s);
        qemu_chr_fe_accept_input(&s->chr);
        return s->rx_data;
    case 1:
        return scn2661_status(s);
    case 2:
        val = s->mode[s->mode_second];
        s->mode_second = !s->mode_second;
        return val;
    default:
        s->mode_second = false;
        return s->command;
    }
}

void scn2661_write(SCN2661State *s, unsigned reg, uint8_t val)
{
    switch (reg & 3) {
    case 0:
        if (s->tx_full) {
            /* the register had a character: send it first */
            timer_del(s->tx_timer);
            qemu_chr_fe_write_all(&s->chr, &s->tx_data, 1);
        }
        s->tx_data = val;
        s->tx_full = true;
        timer_mod(s->tx_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + TX_CHAR_NS);
        break;
    case 1:
        break;
    case 2:
        s->mode[s->mode_second] = val;
        s->mode_second = !s->mode_second;
        break;
    default:
        s->command = val;
        if (val & CR_RESET_ERROR) {
            s->rx_break = false;
        }
        if (!(val & CR_RX_ENABLE)) {
            s->rx_full = false;
        }
        qemu_chr_fe_accept_input(&s->chr);
        break;
    }
    scn2661_update_irq(s);
}

static void scn2661_reset(DeviceState *dev)
{
    SCN2661State *s = SCN2661(dev);

    s->mode[0] = s->mode[1] = s->command = 0;
    s->mode_second = false;
    s->rx_full = s->tx_full = false;
    timer_del(s->tx_timer);
    timer_del(s->rx_timer);
    scn2661_update_irq(s);
}

static void scn2661_realize(DeviceState *dev, Error **errp)
{
    SCN2661State *s = SCN2661(dev);

    s->tx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, scn2661_tx_done, s);
    s->rx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, scn2661_rx_next, s);
    qemu_chr_fe_set_handlers(&s->chr, scn2661_can_receive, scn2661_receive,
                             scn2661_event, NULL, s, NULL, true);
}

static void scn2661_init(Object *obj)
{
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &SCN2661(obj)->irq);
}

static const VMStateDescription vmstate_scn2661 = {
    .name = TYPE_SCN2661,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(mode, SCN2661State, 2),
        VMSTATE_UINT8(command, SCN2661State),
        VMSTATE_BOOL(mode_second, SCN2661State),
        VMSTATE_UINT8(rx_data, SCN2661State),
        VMSTATE_UINT8(tx_data, SCN2661State),
        VMSTATE_BOOL(rx_full, SCN2661State),
        VMSTATE_BOOL(rx_break, SCN2661State),
        VMSTATE_BOOL(tx_full, SCN2661State),
        VMSTATE_TIMER_PTR(tx_timer, SCN2661State),
        VMSTATE_TIMER_PTR(rx_timer, SCN2661State),
        VMSTATE_END_OF_LIST()
    }
};

static const Property scn2661_properties[] = {
    DEFINE_PROP_CHR("chardev", SCN2661State, chr),
};

static void scn2661_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = scn2661_realize;
    dc->vmsd = &vmstate_scn2661;
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, scn2661_reset);
    device_class_set_props(dc, scn2661_properties);
    set_bit(DEVICE_CATEGORY_INPUT, dc->categories);
}

static const TypeInfo scn2661_types[] = {
    {
        .name = TYPE_SCN2661,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(SCN2661State),
        .instance_init = scn2661_init,
        .class_init = scn2661_class_init,
    },
};

DEFINE_TYPES(scn2661_types)
