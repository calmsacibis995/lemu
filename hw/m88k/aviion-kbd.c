/*
 * Keyboard interface of the Data General AViiON 530
 *
 * Copyright (c) 2027 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A PC/AT keyboard at an SCN2661 UART. The clock of the keyboard is also the
 * clock of the UART, and two registers next to it control that:
 *
 *   disable clock          0 holds the clock line low: the keyboard waits
 *   enable transmit clock  0 lets the clock into the transmitter
 *
 * To send, a program holds the clock, loads the transmitter and gives it its
 * clock, and lets the clock line go: the keyboard then takes the byte. As long
 * as the transmitter is empty and the DTR bit of the UART is set, the board
 * keeps both clocks off, and the program waits for that. It may set the bit
 * before or after the byte is out.
 *
 * Reference: "Programming System Control and I/O Registers: AViiON 4600 and
 * 530 Series", Data General 014-002076, chapter 7.
 */

#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/input/ps2.h"
#include "hw/m88k/aviion-kbd.h"
#include "migration/vmstate.h"
#include "trace.h"

#define REG_DATA        0x00
#define REG_STATUS      0x04
#define REG_MODE        0x08
#define REG_COMMAND     0x0c
#define REG_CLOCK       0x10
#define REG_TXCLOCK     0x20

#define SR_TXRDY        0x01
#define SR_RXRDY        0x02
#define SR_CHANGE       0x04    /* the transmitter is empty, or bit 7 changed */
#define SR_FUSE         0x40    /* the fuse is good */
#define SR_TXCLOCK_OFF  0x80

#define CR_TX_ENABLE    0x01
#define CR_DTR          0x02
#define CR_RX_ENABLE    0x04

/* 11 bits at the 12 kHz or so of a keyboard */
#define CHAR_NS         (900 * SCALE_US)

struct AviionKbdState {
    SysBusDevice parent_obj;

    PS2KbdState ps2;
    qemu_irq irq;
    QEMUTimer *timer;           /* a byte is on the line, in or out */

    uint8_t mode[2], command;
    bool mode_second;
    uint8_t rx_data, tx_data;
    bool rx_full, tx_full;
    bool tx_empty;              /* since the last byte went out */
    bool changed;               /* bit 7 of the status, since the last look */
    bool clock_on, txclock_off;
    bool pending;               /* the keyboard has data */
};

static bool kbd_can_send(AviionKbdState *s)
{
    return s->tx_full && (s->command & CR_TX_ENABLE) && s->clock_on &&
           !s->txclock_off;
}

static bool kbd_can_receive(AviionKbdState *s)
{
    return s->pending && !s->tx_full && !s->rx_full &&
           (s->command & CR_RX_ENABLE) && s->clock_on;
}

static void kbd_set_txclock_off(AviionKbdState *s, bool off)
{
    s->changed |= s->txclock_off != off;
    s->txclock_off = off;
}

static void kbd_update(AviionKbdState *s)
{
    if (s->tx_empty && (s->command & CR_DTR)) {
        kbd_set_txclock_off(s, true);
        s->clock_on = false;
    }
    qemu_set_irq(s->irq, s->rx_full);
    if (!kbd_can_send(s) && !kbd_can_receive(s)) {
        timer_del(s->timer);
    } else if (!timer_pending(s->timer)) {
        timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + CHAR_NS);
    }
}

/* The byte has crossed the line */
static void kbd_byte(void *opaque)
{
    AviionKbdState *s = opaque;

    if (kbd_can_send(s)) {
        s->tx_full = false;
        s->tx_empty = true;
        trace_aviion_kbd_send(s->tx_data);
        ps2_write_keyboard(&s->ps2, s->tx_data);
    } else if (kbd_can_receive(s)) {
        s->rx_full = true;
        s->rx_data = ps2_read_data(PS2_DEVICE(&s->ps2));
        trace_aviion_kbd_receive(s->rx_data);
    }
    kbd_update(s);
}

/*
 * The timer runs in another thread, which a busy host can hold up for longer
 * than DG/UX waits for an answer (some 10 ms). It then finds no keyboard, and
 * stops. So a program which looks at the registers gets a byte that is due.
 */
static void kbd_catch_up(AviionKbdState *s)
{
    if (timer_pending(s->timer) &&
        timer_expired(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL))) {
        timer_del(s->timer);
        kbd_byte(s);
    }
}

/* The keyboard has data, or no more */
static void kbd_pending(void *opaque, int n, int level)
{
    AviionKbdState *s = opaque;

    s->pending = level;
    kbd_update(s);
}

uint8_t aviion_kbd_read(AviionKbdState *s, unsigned reg)
{
    uint8_t val;

    kbd_catch_up(s);
    switch (reg) {
    case REG_DATA:
        val = s->rx_data;
        s->rx_full = false;
        kbd_update(s);
        break;
    case REG_STATUS:
        val = SR_FUSE;
        val |= s->tx_full ? 0 : SR_TXRDY;
        val |= s->rx_full ? SR_RXRDY : 0;
        val |= s->tx_empty || s->changed ? SR_CHANGE : 0;
        val |= s->txclock_off ? SR_TXCLOCK_OFF : 0;
        s->changed = false;
        break;
    case REG_MODE:
        val = s->mode[s->mode_second];
        s->mode_second = !s->mode_second;
        break;
    case REG_COMMAND:
        val = s->command;
        s->mode_second = false;
        break;
    default:
        val = 0;
        break;
    }
    trace_aviion_kbd_read(reg, val);
    return val;
}

void aviion_kbd_write(AviionKbdState *s, unsigned reg, uint8_t val)
{
    trace_aviion_kbd_write(reg, val);
    kbd_catch_up(s);
    switch (reg) {
    case REG_DATA:
        s->tx_data = val;
        s->tx_full = true;
        s->tx_empty = false;
        break;
    case REG_MODE:
        s->mode[s->mode_second] = val;
        s->mode_second = !s->mode_second;
        break;
    case REG_COMMAND:
        s->command = val;
        if (!(val & CR_RX_ENABLE)) {
            s->rx_full = false;
        }
        break;
    case REG_CLOCK:
        s->clock_on = val & 1;
        break;
    case REG_TXCLOCK:
        kbd_set_txclock_off(s, val & 1);
        break;
    }
    kbd_update(s);
}

static void kbd_reset_hold(Object *obj, ResetType type)
{
    AviionKbdState *s = AVIION_KBD(obj);

    timer_del(s->timer);
    s->mode[0] = s->mode[1] = s->command = 0;
    s->mode_second = false;
    s->rx_full = s->tx_full = s->tx_empty = s->changed = false;
    s->clock_on = false;
    s->txclock_off = true;
    qemu_irq_lower(s->irq);
}

static void kbd_init(Object *obj)
{
    AviionKbdState *s = AVIION_KBD(obj);

    object_initialize_child(obj, "keyboard", &s->ps2, TYPE_PS2_KBD_DEVICE);
    /* Set 3, and the programs say which keys send a break code */
    qdev_prop_set_bit(DEVICE(&s->ps2), "set3-key-types", true);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static void kbd_realize(DeviceState *dev, Error **errp)
{
    AviionKbdState *s = AVIION_KBD(dev);

    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, kbd_byte, s);
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->ps2), errp)) {
        return;
    }
    qdev_init_gpio_in_named(dev, kbd_pending, "pending", 1);
    qdev_connect_gpio_out(DEVICE(&s->ps2), PS2_DEVICE_IRQ,
                          qdev_get_gpio_in_named(dev, "pending", 0));
}

static const VMStateDescription vmstate_kbd = {
    .name = TYPE_AVIION_KBD,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, AviionKbdState),
        VMSTATE_UINT8_ARRAY(mode, AviionKbdState, 2),
        VMSTATE_UINT8(command, AviionKbdState),
        VMSTATE_BOOL(mode_second, AviionKbdState),
        VMSTATE_UINT8(rx_data, AviionKbdState),
        VMSTATE_UINT8(tx_data, AviionKbdState),
        VMSTATE_BOOL(rx_full, AviionKbdState),
        VMSTATE_BOOL(tx_full, AviionKbdState),
        VMSTATE_BOOL(tx_empty, AviionKbdState),
        VMSTATE_BOOL(changed, AviionKbdState),
        VMSTATE_BOOL(clock_on, AviionKbdState),
        VMSTATE_BOOL(txclock_off, AviionKbdState),
        VMSTATE_BOOL(pending, AviionKbdState),
        VMSTATE_END_OF_LIST()
    }
};

static void kbd_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->desc = "Data General AViiON 530 keyboard interface";
    dc->realize = kbd_realize;
    dc->vmsd = &vmstate_kbd;
    dc->user_creatable = false;
    set_bit(DEVICE_CATEGORY_INPUT, dc->categories);
    RESETTABLE_CLASS(oc)->phases.hold = kbd_reset_hold;
}

static const TypeInfo kbd_types[] = {
    {
        .name = TYPE_AVIION_KBD,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AviionKbdState),
        .instance_init = kbd_init,
        .class_init = kbd_class_init,
    },
};

DEFINE_TYPES(kbd_types)
