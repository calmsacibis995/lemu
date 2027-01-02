/*
 * Western Digital WD1002-SHD, a Winchester controller on the SASI bus
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Two ST-506 drives behind a SASI bus (the ancestor of SCSI) as controller
 * 0.  The host drives the bus by hand, so the model follows the lines: a
 * falling ACK takes the byte, a rising ACK asks for the next one.  Sectors
 * have 512 bytes, 17 on a track; the image is the sectors in their order.
 *
 * Command: opcode, unit << 5 | sector bits 16 to 20, sector bits 8 to 15,
 * sector bits 0 to 7, count (0 is 256), control.
 *
 * Reference: WD1002-SHD OEM manual; the winchester driver (udc.c) of Idris
 * for the PD68 Monoboard.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/block/wd1002shd.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "migration/vmstate.h"
#include "trace.h"

enum {
    CMD_TEST_READY  = 0x00,
    CMD_RECALIBRATE = 0x01,
    CMD_SENSE       = 0x03,
    CMD_FORMAT      = 0x04,
    CMD_VERIFY      = 0x05,
    CMD_READ        = 0x08,
    CMD_WRITE       = 0x0a,
    CMD_SEEK        = 0x0b,
    CMD_PARAMETERS  = 0x0c,
    CMD_PARAMETERS_LONG = 0xc2,
};

enum {
    PHASE_FREE,
    PHASE_COMMAND,
    PHASE_DATA_OUT,
    PHASE_DATA_IN,
    PHASE_STATUS,
    PHASE_MESSAGE,
};

#define STATUS_ERROR        0x02

#define SENSE_OK            0x00
#define SENSE_NOT_READY     0x04
#define SENSE_WRITE_FAULT   0x03
#define SENSE_DATA_ERROR    0x11
#define SENSE_BAD_COMMAND   0x20
#define SENSE_BAD_ADDRESS   0x21

static void wd1002shd_set_req(WD1002SHDState *s, bool req)
{
    s->req = req;
    qemu_set_irq(s->req_out, !req);
}

static int wd1002shd_unit(WD1002SHDState *s)
{
    return s->command[1] >> 5 & (WD1002SHD_UNITS - 1);
}

static BlockBackend *wd1002shd_blk(WD1002SHDState *s)
{
    BlockBackend *blk = s->blk[wd1002shd_unit(s)];

    return blk && blk_is_inserted(blk) ? blk : NULL;
}

static void wd1002shd_phase(WD1002SHDState *s, int phase, uint32_t length)
{
    s->phase = phase;
    s->pos = 0;
    s->length = length;
}

static void wd1002shd_finish(WD1002SHDState *s, uint8_t sense)
{
    s->sense = sense;
    s->error = sense ? STATUS_ERROR : 0;
    trace_wd1002shd_status(sense);
    wd1002shd_phase(s, PHASE_STATUS, 1);
}

static bool wd1002shd_on_disk(WD1002SHDState *s, uint32_t sectors)
{
    return ((int64_t)s->sector + sectors) * WD1002SHD_SECTOR <=
           blk_getlength(wd1002shd_blk(s));
}

static void wd1002shd_next_read(WD1002SHDState *s)
{
    if (!s->sectors_left) {
        wd1002shd_finish(s, SENSE_OK);
    } else if (!wd1002shd_on_disk(s, 1)) {
        wd1002shd_finish(s, SENSE_BAD_ADDRESS);
    } else if (blk_pread(wd1002shd_blk(s),
                         (int64_t)s->sector * WD1002SHD_SECTOR,
                         WD1002SHD_SECTOR, s->buffer, 0) < 0) {
        wd1002shd_finish(s, SENSE_DATA_ERROR);
    } else {
        wd1002shd_phase(s, PHASE_DATA_IN, WD1002SHD_SECTOR);
        s->sector++;
        s->sectors_left--;
    }
}

static void wd1002shd_sector_written(WD1002SHDState *s)
{
    if (blk_pwrite(wd1002shd_blk(s), (int64_t)s->sector * WD1002SHD_SECTOR,
                   WD1002SHD_SECTOR, s->buffer, 0) < 0) {
        wd1002shd_finish(s, SENSE_WRITE_FAULT);
        return;
    }
    s->sector++;
    if (--s->sectors_left) {
        wd1002shd_phase(s, PHASE_DATA_OUT, WD1002SHD_SECTOR);
    } else {
        wd1002shd_finish(s, SENSE_OK);
    }
}

static void wd1002shd_execute(WD1002SHDState *s)
{
    uint8_t *cmd = s->command;
    BlockBackend *blk = wd1002shd_blk(s);

    s->sector = (cmd[1] & 0x1f) << 16 | cmd[2] << 8 | cmd[3];
    s->sectors_left = cmd[4] ?: 256;
    trace_wd1002shd_command(cmd[0], wd1002shd_unit(s), s->sector,
                            s->sectors_left);

    /* the commands that need no drive */
    switch (cmd[0]) {
    case CMD_SENSE:
        s->buffer[0] = s->sense;
        s->buffer[1] = cmd[1] & 0xe0;
        s->buffer[2] = s->buffer[3] = 0;
        s->sectors_left = 0;
        wd1002shd_phase(s, PHASE_DATA_IN, 4);
        return;
    case CMD_PARAMETERS:
        /* the image says how large the disk is */
        wd1002shd_phase(s, PHASE_DATA_OUT, 8);
        return;
    case CMD_PARAMETERS_LONG:
        wd1002shd_phase(s, PHASE_DATA_OUT, 10);
        return;
    default:
        break;
    }

    if (!blk) {
        wd1002shd_finish(s, SENSE_NOT_READY);
        return;
    }
    switch (cmd[0]) {
    case CMD_TEST_READY:
    case CMD_RECALIBRATE:
        wd1002shd_finish(s, SENSE_OK);
        break;
    case CMD_SEEK:
    case CMD_VERIFY:
        wd1002shd_finish(s, wd1002shd_on_disk(s, 1) ? SENSE_OK :
                                                      SENSE_BAD_ADDRESS);
        break;
    case CMD_READ:
        wd1002shd_next_read(s);
        break;
    case CMD_WRITE:
        if (!wd1002shd_on_disk(s, s->sectors_left)) {
            wd1002shd_finish(s, SENSE_BAD_ADDRESS);
        } else if (!blk_is_writable(blk)) {
            wd1002shd_finish(s, SENSE_WRITE_FAULT);
        } else {
            wd1002shd_phase(s, PHASE_DATA_OUT, WD1002SHD_SECTOR);
        }
        break;
    case CMD_FORMAT: {
        int64_t start = (int64_t)s->sector * WD1002SHD_SECTOR;
        int64_t size = blk_getlength(blk);

        if (start >= size) {
            wd1002shd_finish(s, SENSE_BAD_ADDRESS);
        } else {
            wd1002shd_finish(s, blk_is_writable(blk) &&
                blk_pwrite_zeroes(blk, start, size - start, 0) >= 0 ?
                SENSE_OK : SENSE_WRITE_FAULT);
        }
        break;
    }
    default:
        qemu_log_mask(LOG_UNIMP, "wd1002shd: command 0x%02x\n", cmd[0]);
        wd1002shd_finish(s, SENSE_BAD_COMMAND);
        break;
    }
}

/* -------- the bus -------- */

uint8_t wd1002shd_lines(WD1002SHDState *s)
{
    uint8_t low = s->req ? WD1002SHD_REQ : 0;

    switch (s->phase) {
    case PHASE_FREE:
        return 0xff;
    case PHASE_COMMAND:
        low |= WD1002SHD_BUSY | WD1002SHD_CD;
        break;
    case PHASE_DATA_OUT:
        low |= WD1002SHD_BUSY;
        break;
    case PHASE_DATA_IN:
        low |= WD1002SHD_BUSY | WD1002SHD_IO;
        break;
    case PHASE_STATUS:
        low |= WD1002SHD_BUSY | WD1002SHD_CD | WD1002SHD_IO;
        break;
    default:
        low |= WD1002SHD_BUSY | WD1002SHD_CD | WD1002SHD_IO | WD1002SHD_MSG;
        break;
    }
    return ~low;
}

uint8_t wd1002shd_data(WD1002SHDState *s)
{
    switch (s->phase) {
    case PHASE_DATA_IN:
        return ~s->buffer[s->pos];
    case PHASE_STATUS:
        return ~s->error;
    default:
        return 0xff;    /* the message is 0, too */
    }
}

void wd1002shd_drive_data(WD1002SHDState *s, uint8_t levels)
{
    s->out = ~levels;
}

/* ACK has gone away: the byte is done */
static void wd1002shd_next(WD1002SHDState *s)
{
    if (++s->pos == s->length) {
        switch (s->phase) {
        case PHASE_COMMAND:
            wd1002shd_execute(s);
            break;
        case PHASE_DATA_OUT:
            if (s->command[0] == CMD_WRITE) {
                wd1002shd_sector_written(s);
            } else {
                wd1002shd_finish(s, SENSE_OK);
            }
            break;
        case PHASE_DATA_IN:
            if (s->command[0] == CMD_READ) {
                wd1002shd_next_read(s);
            } else {
                wd1002shd_finish(s, SENSE_OK);
            }
            break;
        case PHASE_STATUS:
            wd1002shd_phase(s, PHASE_MESSAGE, 1);
            break;
        default:
            s->phase = PHASE_FREE;
            break;
        }
    }
    if (s->phase != PHASE_FREE) {
        wd1002shd_set_req(s, true);
    }
}

void wd1002shd_drive(WD1002SHDState *s, bool rst, bool sel, bool ack)
{
    bool acked = !ack, selected = !sel;

    if (!rst) {
        s->phase = PHASE_FREE;
        wd1002shd_set_req(s, false);
    } else if (s->phase == PHASE_FREE) {
        /* bit 0 is this controller; it is there when SEL goes away */
        if (selected && !s->sel && (s->out & 1)) {
            wd1002shd_phase(s, PHASE_COMMAND, WD1002SHD_COMMAND);
        }
    } else if (s->sel && !selected && s->phase == PHASE_COMMAND && !s->pos) {
        wd1002shd_set_req(s, true);
    } else if (acked && !s->ack && s->req) {
        if (s->phase == PHASE_COMMAND) {
            s->command[s->pos] = s->out;
        } else if (s->phase == PHASE_DATA_OUT) {
            s->buffer[s->pos] = s->out;
        }
        wd1002shd_set_req(s, false);
    } else if (!acked && s->ack && !s->req) {
        wd1002shd_next(s);
    }
    s->ack = acked;
    s->sel = selected;
}

/* -------- the device -------- */

static void wd1002shd_reset(DeviceState *dev)
{
    WD1002SHDState *s = WD1002SHD(dev);

    s->phase = PHASE_FREE;
    s->ack = s->sel = false;
    s->sense = SENSE_OK;
    wd1002shd_set_req(s, false);
}

static void wd1002shd_realize(DeviceState *dev, Error **errp)
{
    WD1002SHDState *s = WD1002SHD(dev);

    for (int i = 0; i < WD1002SHD_UNITS; i++) {
        BlockBackend *blk = s->blk[i];
        uint64_t perm = BLK_PERM_CONSISTENT_READ;

        if (!blk || !blk_is_inserted(blk)) {
            continue;
        }
        if (blk_supports_write_perm(blk)) {
            perm |= BLK_PERM_WRITE;
        }
        if (blk_set_perm(blk, perm, BLK_PERM_ALL, errp) < 0) {
            return;
        }
    }
}

static void wd1002shd_init(Object *obj)
{
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &WD1002SHD(obj)->req_out);
}

static int wd1002shd_post_load(void *opaque, int version_id)
{
    WD1002SHDState *s = opaque;

    return s->phase > PHASE_MESSAGE || s->length > WD1002SHD_SECTOR ||
           (s->phase == PHASE_COMMAND && s->length > WD1002SHD_COMMAND) ||
           (s->phase != PHASE_FREE && s->pos >= s->length) ? -EINVAL : 0;
}

static const VMStateDescription vmstate_wd1002shd = {
    .name = TYPE_WD1002SHD,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = wd1002shd_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(phase, WD1002SHDState),
        VMSTATE_BOOL(req, WD1002SHDState),
        VMSTATE_BOOL(ack, WD1002SHDState),
        VMSTATE_BOOL(sel, WD1002SHDState),
        VMSTATE_UINT8(out, WD1002SHDState),
        VMSTATE_UINT8_ARRAY(command, WD1002SHDState, WD1002SHD_COMMAND),
        VMSTATE_UINT8(sense, WD1002SHDState),
        VMSTATE_UINT8(error, WD1002SHDState),
        VMSTATE_UINT8_ARRAY(buffer, WD1002SHDState, WD1002SHD_SECTOR),
        VMSTATE_UINT32(pos, WD1002SHDState),
        VMSTATE_UINT32(length, WD1002SHDState),
        VMSTATE_UINT32(sector, WD1002SHDState),
        VMSTATE_UINT32(sectors_left, WD1002SHDState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property wd1002shd_properties[] = {
    DEFINE_PROP_DRIVE("drive0", WD1002SHDState, blk[0]),
    DEFINE_PROP_DRIVE("drive1", WD1002SHDState, blk[1]),
};

static void wd1002shd_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = wd1002shd_realize;
    dc->vmsd = &vmstate_wd1002shd;
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, wd1002shd_reset);
    device_class_set_props(dc, wd1002shd_properties);
    set_bit(DEVICE_CATEGORY_STORAGE, dc->categories);
}

static const TypeInfo wd1002shd_types[] = {
    {
        .name = TYPE_WD1002SHD,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(WD1002SHDState),
        .instance_init = wd1002shd_init,
        .class_init = wd1002shd_class_init,
    },
};

DEFINE_TYPES(wd1002shd_types)
