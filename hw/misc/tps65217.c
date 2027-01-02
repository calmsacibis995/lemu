/*
 * TI TPS65217 power management chip, as on the BeagleBone
 *
 * It keeps its registers, turns the machine off when the PWR_EN pin goes
 * low and software asked for that, and raises an interrupt when the power
 * button is pressed (the monitor command system_powerdown).
 * See the TPS65217x data sheet (SLVSB64).
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/core/irq.h"
#include "hw/i2c/i2c.h"
#include "migration/vmstate.h"
#include "qemu/module.h"
#include "system/runstate.h"

#define TPS_CHIPID          0x00
#define TPS_PPATH           0x01
#define TPS_INT             0x02
#define TPS_STATUS          0x0a
#define TPS_PGOOD           0x0c
#define TPS_NUM_REGS        0x1f

#define CHIPID_TPS65217C    0xe2    /* revision 1.2 */
#define INT_PBI             0x04
#define INT_PBM             0x40    /* 1: no interrupt for the button */
#define STATUS_OFF          0x80
#define STATUS_ACPWR        0x08
#define STATUS_PB           0x01

OBJECT_DECLARE_SIMPLE_TYPE(TPS65217State, TPS65217)

struct TPS65217State {
    I2CSlave parent_obj;

    qemu_irq irq;               /* the nINT pin, turned around */
    Notifier powerdown;
    uint8_t regs[TPS_NUM_REGS];
    uint8_t ptr;
    bool got_ptr;
};

static void tps_update_irq(TPS65217State *s)
{
    uint8_t v = s->regs[TPS_INT];

    qemu_set_irq(s->irq, (v & 7 & ~(v >> 4)) != 0);
}

static void tps_powerdown(Notifier *n, void *opaque)
{
    TPS65217State *s = container_of(n, TPS65217State, powerdown);

    s->regs[TPS_INT] |= INT_PBI;
    tps_update_irq(s);
}

static void tps_pwr_en(void *opaque, int n, int level)
{
    TPS65217State *s = opaque;

    if (!level && (s->regs[TPS_STATUS] & STATUS_OFF)) {
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
    }
}

static int tps_event(I2CSlave *i2c, enum i2c_event event)
{
    TPS65217State *s = TPS65217(i2c);

    if (event == I2C_START_SEND) {
        s->got_ptr = false;
    }
    return 0;
}

static uint8_t tps_recv(I2CSlave *i2c)
{
    TPS65217State *s = TPS65217(i2c);
    uint8_t reg = s->ptr++;
    uint8_t value;

    if (reg >= TPS_NUM_REGS) {
        return 0;
    }
    value = s->regs[reg];
    if (reg == TPS_INT) {       /* reading clears it */
        s->regs[reg] &= 0xf0;
        tps_update_irq(s);
    }
    return value;
}

static int tps_send(I2CSlave *i2c, uint8_t data)
{
    TPS65217State *s = TPS65217(i2c);
    uint8_t reg;

    if (!s->got_ptr) {
        s->ptr = data;
        s->got_ptr = true;
        return 0;
    }
    reg = s->ptr++;
    switch (reg) {
    case TPS_CHIPID:
    case TPS_PGOOD:
        break;
    case TPS_INT:
        s->regs[reg] = (s->regs[reg] & 0x0f) | (data & 0x70);
        tps_update_irq(s);
        break;
    case TPS_STATUS:
        s->regs[reg] = (s->regs[reg] & 0x0f) | (data & STATUS_OFF);
        break;
    default:
        if (reg < TPS_NUM_REGS) {
            s->regs[reg] = data;
        }
        break;
    }
    return 0;
}

static void tps_reset(DeviceState *dev)
{
    TPS65217State *s = TPS65217(dev);
    static const uint8_t init[TPS_NUM_REGS] = {
        [TPS_CHIPID] = CHIPID_TPS65217C, [TPS_PPATH] = 0x3d,
        [0x03] = 0xb1, 0x80, 0xb2, 0x01, 0x00, 0x00,
        [TPS_STATUS] = STATUS_ACPWR, [TPS_PGOOD] = 0x7f,
        [0x0d] = 0x0c, 0x1e, 0x8e, 0x8e, 0x06, 0x09, 0x38, 0x26, 0x3f, 0x7f,
        [0x18] = 0x03, 0x15, 0x5f, 0x32, 0x40, 0x20, 0x00,
    };

    memcpy(s->regs, init, sizeof(init));
    s->ptr = 0;
    s->got_ptr = false;
    tps_update_irq(s);
}

static const VMStateDescription vmstate_tps65217 = {
    .name = TYPE_TPS65217,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TPS65217State),
        VMSTATE_UINT8_ARRAY(regs, TPS65217State, TPS_NUM_REGS),
        VMSTATE_UINT8(ptr, TPS65217State),
        VMSTATE_BOOL(got_ptr, TPS65217State),
        VMSTATE_END_OF_LIST()
    }
};

static void tps_realize(DeviceState *dev, Error **errp)
{
    TPS65217State *s = TPS65217(dev);

    s->powerdown.notify = tps_powerdown;
    qemu_register_powerdown_notifier(&s->powerdown);
}

static void tps_init(Object *obj)
{
    TPS65217State *s = TPS65217(obj);

    qdev_init_gpio_out(DEVICE(obj), &s->irq, 1);
    qdev_init_gpio_in_named(DEVICE(obj), tps_pwr_en, "pwr-en", 1);
}

static void tps_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *sc = I2C_SLAVE_CLASS(klass);

    dc->desc = "TPS65217 power management chip";
    dc->realize = tps_realize;
    dc->vmsd = &vmstate_tps65217;
    /* it needs a board that wires its pins */
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, tps_reset);
    sc->event = tps_event;
    sc->recv = tps_recv;
    sc->send = tps_send;
}

static const TypeInfo tps65217_types[] = {
    {
        .name = TYPE_TPS65217,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(TPS65217State),
        .instance_init = tps_init,
        .class_init = tps_class_init,
    },
};

DEFINE_TYPES(tps65217_types)
