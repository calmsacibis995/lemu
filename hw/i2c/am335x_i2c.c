/*
 * TI AM335x I2C controller
 *
 * Only the master side. A transfer moves as many bytes as the CNT register
 * says, one at a time through the DATA register.
 * See the AM335x Technical Reference Manual (SPRUH73), chapter 21.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "hw/i2c/i2c.h"
#include "migration/vmstate.h"
#include "qemu/log.h"
#include "qemu/module.h"

#define I2C_REVNB_LO        0x00
#define I2C_REVNB_HI        0x04
#define I2C_SYSC            0x10
#define I2C_IRQSTATUS_RAW   0x24
#define I2C_IRQSTATUS       0x28
#define I2C_IRQENABLE_SET   0x2c
#define I2C_IRQENABLE_CLR   0x30
#define I2C_WE              0x34
#define I2C_SYSS            0x90
#define I2C_BUF             0x94
#define I2C_CNT             0x98
#define I2C_DATA            0x9c
#define I2C_CON             0xa4
#define I2C_SA              0xac
#define I2C_BUFSTAT         0xc0
#define I2C_SIZE            0x1000
#define I2C_REGS            (0xd8 / 4)

#define CON_STT             (1 << 0)
#define CON_STP             (1 << 1)
#define CON_TRX             (1 << 9)
#define CON_MST             (1 << 10)
#define CON_EN              (1 << 15)

#define ST_NACK             (1 << 1)
#define ST_ARDY             (1 << 2)
#define ST_RRDY             (1 << 3)
#define ST_XRDY             (1 << 4)
#define ST_BF               (1 << 8)
#define ST_BB               (1 << 12)

OBJECT_DECLARE_SIMPLE_TYPE(AM335xI2CState, AM335X_I2C)

struct AM335xI2CState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    I2CBus *bus;

    uint32_t regs[I2C_REGS];
    uint32_t status;            /* the bits that stay until written */
    uint32_t irqenable;
    uint32_t left;              /* bytes still to move */
    bool active;                /* between START and STOP */
};

static uint32_t i2c_status(AM335xI2CState *s)
{
    uint32_t status = s->status;

    if (s->left) {
        status |= s->regs[I2C_CON / 4] & CON_TRX ? ST_XRDY : ST_RRDY;
    }
    if (s->active) {
        status |= ST_BB;
    }
    return status;
}

static void i2c_update_irq(AM335xI2CState *s)
{
    qemu_set_irq(s->irq, !!(i2c_status(s) & s->irqenable));
}

static void i2c_stop(AM335xI2CState *s)
{
    if (s->active) {
        i2c_end_transfer(s->bus);
        s->active = false;
        s->status |= ST_BF;
    }
}

static void i2c_done(AM335xI2CState *s)
{
    s->left = 0;
    if (s->regs[I2C_CON / 4] & CON_STP) {
        i2c_stop(s);
    }
    s->regs[I2C_CON / 4] &= ~(CON_STT | CON_STP);
    s->status |= ST_ARDY;
}

static void i2c_no_answer(AM335xI2CState *s)
{
    s->status |= ST_NACK;
    i2c_done(s);
}

static void i2c_start(AM335xI2CState *s)
{
    uint32_t count = s->regs[I2C_CNT / 4] & 0xffff;
    bool recv = !(s->regs[I2C_CON / 4] & CON_TRX);

    s->active = true;
    if (i2c_start_transfer(s->bus, s->regs[I2C_SA / 4] & 0x7f, recv)) {
        i2c_no_answer(s);
        return;
    }
    s->left = count ? count : 0x10000;
}

static void i2c_reset(DeviceState *dev)
{
    AM335xI2CState *s = AM335X_I2C(dev);

    i2c_stop(s);
    memset(s->regs, 0, sizeof(s->regs));
    s->status = 0;
    s->irqenable = 0;
    s->left = 0;
    i2c_update_irq(s);
}

static uint64_t i2c_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xI2CState *s = opaque;
    uint32_t value;

    switch (offset) {
    case I2C_REVNB_LO:
        return 0x000b;
    case I2C_REVNB_HI:
        return 0x5040;
    case I2C_IRQSTATUS_RAW:
        return i2c_status(s);
    case I2C_IRQSTATUS:
        return i2c_status(s) & s->irqenable;
    case I2C_IRQENABLE_SET:
    case I2C_IRQENABLE_CLR:
        return s->irqenable;
    case I2C_SYSS:                  /* reset done, once it is enabled */
        return !!(s->regs[I2C_CON / 4] & CON_EN);
    case I2C_CNT:
        return s->left ? s->left & 0xffff : s->regs[offset / 4];
    case I2C_DATA:
        if (!s->left || (s->regs[I2C_CON / 4] & CON_TRX)) {
            return 0;
        }
        value = i2c_recv(s->bus);
        if (--s->left == 0) {
            i2c_done(s);
        }
        i2c_update_irq(s);
        return value;
    case I2C_BUFSTAT:
        return 2 << 14;             /* FIFOs of 32 bytes, empty */
    default:
        if (offset / 4 < I2C_REGS) {
            return s->regs[offset / 4];
        }
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void i2c_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    AM335xI2CState *s = opaque;

    switch (offset) {
    case I2C_SYSC:
        if (value & 2) {
            i2c_reset(DEVICE(s));
        }
        s->regs[offset / 4] = value & ~2;
        break;
    case I2C_IRQSTATUS_RAW:
        s->status |= value & 0x7fff;
        break;
    case I2C_IRQSTATUS:
        s->status &= ~value;
        break;
    case I2C_IRQENABLE_SET:
        s->irqenable |= value & 0x7fff;
        break;
    case I2C_IRQENABLE_CLR:
        s->irqenable &= ~value;
        break;
    case I2C_DATA:
        if (!s->left || !(s->regs[I2C_CON / 4] & CON_TRX)) {
            break;
        }
        if (i2c_send(s->bus, value)) {
            i2c_no_answer(s);
        } else if (--s->left == 0) {
            i2c_done(s);
        }
        break;
    case I2C_CON:
        s->regs[offset / 4] = value & 0xffff;
        if (!(value & CON_EN)) {
            i2c_stop(s);
            s->left = 0;
            s->status = 0;
        } else if ((value & (CON_MST | CON_STT)) == (CON_MST | CON_STT)) {
            i2c_start(s);
        } else if ((value & CON_STP) && !s->left) {
            i2c_done(s);
        }
        break;
    case I2C_SYSS:
    case I2C_BUFSTAT:
        break;
    default:
        if (offset / 4 < I2C_REGS) {
            s->regs[offset / 4] = value & 0xffff;
            break;
        }
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
    i2c_update_irq(s);
}

static const MemoryRegionOps i2c_ops = {
    .read = i2c_read,
    .write = i2c_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static const VMStateDescription vmstate_i2c = {
    .name = TYPE_AM335X_I2C,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, AM335xI2CState, I2C_REGS),
        VMSTATE_UINT32(status, AM335xI2CState),
        VMSTATE_UINT32(irqenable, AM335xI2CState),
        VMSTATE_UINT32(left, AM335xI2CState),
        VMSTATE_BOOL(active, AM335xI2CState),
        VMSTATE_END_OF_LIST()
    }
};

static void i2c_instance_init(Object *obj)
{
    AM335xI2CState *s = AM335X_I2C(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &i2c_ops, s, TYPE_AM335X_I2C,
                          I2C_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    s->bus = i2c_init_bus(DEVICE(obj), "i2c");
}

static void i2c_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x I2C controller";
    dc->vmsd = &vmstate_i2c;
    device_class_set_legacy_reset(dc, i2c_reset);
}

static const TypeInfo am335x_i2c_types[] = {
    {
        .name = TYPE_AM335X_I2C,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xI2CState),
        .instance_init = i2c_instance_init,
        .class_init = i2c_class_init,
    },
};

DEFINE_TYPES(am335x_i2c_types)
