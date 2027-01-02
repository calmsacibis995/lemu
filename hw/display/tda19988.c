/*
 * NXP TDA19988 HDMI transmitter, as on the BeagleBone Black
 *
 * Two chips on the I2C bus in one: the HDMI part, with pages of 256
 * registers, and the CEC part, which also says if a display is connected.
 * It reads the display's EDID for the guest. There is no picture: the
 * AM335x display controller is not emulated yet.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/display/edid.h"
#include "hw/i2c/i2c.h"
#include "migration/vmstate.h"
#include "qemu/module.h"

#define PAGE_SELECT         0xff
#define PAGE_CTRL           0x00
#define PAGE_EDID           0x09

/* page 0 */
#define R_VERSION_LSB       0x00
#define R_VERSION_MSB       0x02
#define R_INT_FLAGS_2       0x11
#define INT_EDID_READ       0x02

/* page 9 */
#define R_EDID_CTRL         0xfa
#define R_EDID_OFFSET       0xfc
#define R_EDID_SEGMENT      0xfe

#define CEC_RXSHPDLEV       0xfe    /* receiver sense, hot plug level */

#define TDA_PAGES           0x14
#define TDA_EDID_SIZE       256

OBJECT_DECLARE_SIMPLE_TYPE(TDA19988State, TDA19988)

struct TDA19988State {
    I2CSlave parent_obj;

    bool cec;                   /* this is the CEC part */
    uint8_t edid[TDA_EDID_SIZE];
    uint8_t regs[TDA_PAGES][256];
    uint8_t page;
    uint8_t ptr;
    bool got_ptr;
};

static int tda_event(I2CSlave *i2c, enum i2c_event event)
{
    TDA19988State *s = TDA19988(i2c);

    if (event == I2C_START_SEND) {
        s->got_ptr = false;
    }
    return 0;
}

static uint8_t tda_recv(I2CSlave *i2c)
{
    TDA19988State *s = TDA19988(i2c);
    uint8_t reg = s->ptr++;
    uint8_t value;

    if (reg == PAGE_SELECT && !s->cec) {
        return s->page;
    }
    if (s->page >= TDA_PAGES) {
        return 0;
    }
    value = s->regs[s->page][reg];
    if (s->page == PAGE_CTRL && reg == R_INT_FLAGS_2 && !s->cec) {
        s->regs[s->page][reg] = 0;
    }
    return value;
}

static void tda_read_edid(TDA19988State *s)
{
    unsigned from = s->regs[PAGE_EDID][R_EDID_SEGMENT] * 256 +
                    s->regs[PAGE_EDID][R_EDID_OFFSET];

    for (int i = 0; i < 128; i++) {
        s->regs[PAGE_EDID][i] = from + i < TDA_EDID_SIZE ? s->edid[from + i]
                                                         : 0;
    }
    s->regs[PAGE_CTRL][R_INT_FLAGS_2] |= INT_EDID_READ;
}

static int tda_send(I2CSlave *i2c, uint8_t data)
{
    TDA19988State *s = TDA19988(i2c);
    uint8_t reg;

    if (!s->got_ptr) {
        s->ptr = data;
        s->got_ptr = true;
        return 0;
    }
    reg = s->ptr++;
    if (s->cec) {
        if (reg != CEC_RXSHPDLEV) {
            s->regs[0][reg] = data;
        }
        return 0;
    }
    if (reg == PAGE_SELECT) {
        s->page = data;
        return 0;
    }
    if (s->page >= TDA_PAGES ||
        (s->page == PAGE_CTRL &&
         (reg == R_VERSION_LSB || reg == R_VERSION_MSB))) {
        return 0;
    }
    s->regs[s->page][reg] = data;
    if (s->page == PAGE_EDID && reg == R_EDID_CTRL && (data & 1)) {
        tda_read_edid(s);
    }
    return 0;
}

static void tda_reset(DeviceState *dev)
{
    TDA19988State *s = TDA19988(dev);

    memset(s->regs, 0, sizeof(s->regs));
    s->page = 0;
    s->ptr = 0;
    s->got_ptr = false;
    if (s->cec) {
        s->regs[0][CEC_RXSHPDLEV] = 0x03;   /* a display is connected */
    } else {
        s->regs[PAGE_CTRL][R_VERSION_LSB] = 0x31;
        s->regs[PAGE_CTRL][R_VERSION_MSB] = 0x03;
    }
}

static const VMStateDescription vmstate_tda19988 = {
    .name = TYPE_TDA19988,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TDA19988State),
        VMSTATE_UINT8_2DARRAY(regs, TDA19988State, TDA_PAGES, 256),
        VMSTATE_UINT8(page, TDA19988State),
        VMSTATE_UINT8(ptr, TDA19988State),
        VMSTATE_BOOL(got_ptr, TDA19988State),
        VMSTATE_END_OF_LIST()
    }
};

static void tda_realize(DeviceState *dev, Error **errp)
{
    TDA19988State *s = TDA19988(dev);
    qemu_edid_info info = {
        .prefx = 1024,
        .prefy = 768,
    };

    qemu_edid_generate(s->edid, sizeof(s->edid), &info);
}

static void tda_cec_init(Object *obj)
{
    TDA19988(obj)->cec = true;
}

static void tda_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *sc = I2C_SLAVE_CLASS(klass);

    dc->desc = "TDA19988 HDMI transmitter";
    dc->realize = tda_realize;
    dc->vmsd = &vmstate_tda19988;
    device_class_set_legacy_reset(dc, tda_reset);
    sc->event = tda_event;
    sc->recv = tda_recv;
    sc->send = tda_send;
}

static const TypeInfo tda19988_types[] = {
    {
        .name = TYPE_TDA19988,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(TDA19988State),
        .class_init = tda_class_init,
    },
    {
        .name = TYPE_TDA19988_CEC,
        .parent = TYPE_TDA19988,
        .instance_init = tda_cec_init,
    },
};

DEFINE_TYPES(tda19988_types)
