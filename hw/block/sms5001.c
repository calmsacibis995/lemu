/*
 * SMS FT5001 series disk controller, as on the Omnibyte OB68K1A
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A controller for two Winchester disks and two 8-inch floppy drives on a
 * parallel port, a 68230.  Port B is the data bus with its handshake; port A
 * has RESET and SEL to the controller and six status lines from it.
 *
 * A command: SEL up, BUSY goes up; SEL down, REQ and CON go up; six bytes;
 * CON goes down.  CONFLAG is then up if the command was good.  Then the data
 * and two status bytes, and the lines are as in the idle state again.
 *
 *   byte 0  4 format, 8 read, 10 write
 *   byte 1  unit (bits 5 and 6), sector bits 16 to 20
 *   byte 2  sector bits 8 to 15
 *   byte 3  sector bits 0 to 7
 *   byte 4  sectors, 0 is 256
 *   byte 5  format: 1 is 256 bytes in a sector, 2 is 512, 4 is 128
 *
 * There was no manual for this model: the protocol is what the sources of
 * Idris/S68K 2.1 (sms.c, smsfmt.c and the boot ROM's io.c, 1982) use.
 */

#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/block/sms5001.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "migration/vmstate.h"
#include "trace.h"

/* Port A */
#define LINE_RESET      0x80
#define LINE_SEL        0x40
#define LINE_CONFLAG    0x20
#define LINE_REQ        0x10
#define LINE_OUT        0x08
#define LINE_CON        0x02
#define LINE_BUSY       0x01

enum {
    CMD_FORMAT = 4,
    CMD_READ = 8,
    CMD_WRITE = 10,
};

enum {
    PHASE_IDLE,
    PHASE_SELECTED,
    PHASE_COMMAND,
    PHASE_READ,
    PHASE_WRITE,
    PHASE_STATUS,
};

/* In the first status byte; the guests test only for 0 */
#define ERROR_COMMAND   0x01
#define ERROR_DRIVE     0x02

/* A floppy's track 0 always has 26 sectors of 128 bytes on a side */
#define TRACK0_SECTORS  26
#define TRACK0_BYTES    (26 * 128)

static int sms5001_unit(SMS5001State *s)
{
    return s->command[1] >> 5 & (SMS5001_UNITS - 1);
}

static BlockBackend *sms5001_blk(SMS5001State *s)
{
    BlockBackend *blk = s->blk[sms5001_unit(s)];

    return blk && blk_is_inserted(blk) ? blk : NULL;
}

static uint32_t sms5001_sector_size(SMS5001State *s)
{
    switch (s->command[5]) {
    case 1:
        return 256;
    case 2:
        return 512;
    case 4:
        return 128;
    default:
        return 0;
    }
}

/* Byte offset of the current sector, or -1 if it is not on the disk */
static int64_t sms5001_offset(SMS5001State *s, BlockBackend *blk)
{
    uint32_t size = sms5001_sector_size(s);
    int64_t offset = (int64_t)s->sector * size;

    if (sms5001_unit(s) >= 2 && size != 128) {
        int sides = size == 256 ? 1 : 2;
        int skip = sides * TRACK0_SECTORS;

        if (s->sector < skip) {
            return -1;
        }
        offset = sides * TRACK0_BYTES + (int64_t)(s->sector - skip) * size;
    }
    return offset + size <= blk_getlength(blk) ? offset : -1;
}

static void sms5001_finish(SMS5001State *s, uint8_t error)
{
    s->phase = PHASE_STATUS;
    s->status[0] = error;
    s->status[1] = 0;
    s->pos = 0;
    s->length = sizeof(s->status);
    trace_sms5001_status(error);
}

/* Get the next sector of a read, or end it */
static void sms5001_next_read(SMS5001State *s)
{
    BlockBackend *blk = sms5001_blk(s);
    int64_t offset;

    if (!s->sectors_left) {
        sms5001_finish(s, 0);
        return;
    }
    offset = blk ? sms5001_offset(s, blk) : -1;
    if (offset < 0 || blk_pread(blk, offset, s->length, s->buffer, 0) < 0) {
        sms5001_finish(s, ERROR_DRIVE);
        return;
    }
    s->pos = 0;
    s->sector++;
    s->sectors_left--;
}

static void sms5001_end_of_sector_write(SMS5001State *s)
{
    BlockBackend *blk = sms5001_blk(s);
    int64_t offset = blk ? sms5001_offset(s, blk) : -1;

    if (offset < 0 || !blk_is_writable(blk) ||
        blk_pwrite(blk, offset, s->length, s->buffer, 0) < 0) {
        sms5001_finish(s, ERROR_DRIVE);
        return;
    }
    s->pos = 0;
    s->sector++;
    if (!--s->sectors_left) {
        sms5001_finish(s, 0);
    }
}

static void sms5001_execute(SMS5001State *s)
{
    uint8_t *cmd = s->command;
    BlockBackend *blk = sms5001_blk(s);

    s->sector = (cmd[1] & 0x1f) << 16 | cmd[2] << 8 | cmd[3];
    s->sectors_left = cmd[4] ?: 256;
    s->length = sms5001_sector_size(s);
    s->pos = 0;
    trace_sms5001_command(cmd[0], sms5001_unit(s), s->sector,
                          s->sectors_left, s->length);
    if (!s->length) {
        sms5001_finish(s, ERROR_COMMAND);
        return;
    }
    if (!blk) {
        sms5001_finish(s, ERROR_DRIVE);
        return;
    }
    switch (cmd[0]) {
    case CMD_READ:
        s->phase = PHASE_READ;
        sms5001_next_read(s);
        break;
    case CMD_WRITE:
        if (!blk_is_writable(blk) || sms5001_offset(s, blk) < 0) {
            sms5001_finish(s, ERROR_DRIVE);
            break;
        }
        s->phase = PHASE_WRITE;
        break;
    case CMD_FORMAT:
        if (!blk_is_writable(blk) ||
            blk_pwrite_zeroes(blk, 0, blk_getlength(blk), 0) < 0) {
            sms5001_finish(s, ERROR_DRIVE);
            break;
        }
        sms5001_finish(s, 0);
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "sms5001: command %d\n", cmd[0]);
        sms5001_finish(s, ERROR_COMMAND);
        break;
    }
}

/* -------- the lines -------- */

static uint8_t sms5001_pins(void *opaque, int port)
{
    SMS5001State *s = opaque;

    if (port != MC68230_PORT_A) {
        return 0xff;
    }
    switch (s->phase) {
    case PHASE_SELECTED:
        return LINE_BUSY;
    case PHASE_COMMAND:
        return LINE_BUSY | LINE_REQ | LINE_CON | LINE_OUT;
    case PHASE_READ:
        return LINE_BUSY | LINE_REQ | LINE_CONFLAG;
    case PHASE_WRITE:
        return LINE_BUSY | LINE_REQ | LINE_CONFLAG | LINE_OUT;
    case PHASE_STATUS:
        return LINE_BUSY | LINE_REQ;
    default:
        return LINE_CONFLAG | LINE_OUT;
    }
}

static void sms5001_drive(void *opaque, int port, uint8_t levels)
{
    SMS5001State *s = opaque;
    bool sel = levels & LINE_SEL;

    if (port != MC68230_PORT_A) {
        return;
    }
    if (levels & LINE_RESET) {
        s->phase = PHASE_IDLE;
    } else if (s->phase == PHASE_IDLE && sel && !s->selected) {
        s->phase = PHASE_SELECTED;
    } else if (s->phase == PHASE_SELECTED && !sel) {
        s->phase = PHASE_COMMAND;
        s->pos = 0;
    }
    s->selected = sel;
}

static bool sms5001_can_put(void *opaque)
{
    SMS5001State *s = opaque;

    return s->phase == PHASE_COMMAND || s->phase == PHASE_WRITE;
}

static void sms5001_put(void *opaque, uint8_t val)
{
    SMS5001State *s = opaque;

    if (s->phase == PHASE_COMMAND) {
        s->command[s->pos++] = val;
        if (s->pos == SMS5001_COMMAND) {
            sms5001_execute(s);
        }
    } else if (s->phase == PHASE_WRITE) {
        s->buffer[s->pos++] = val;
        if (s->pos == s->length) {
            sms5001_end_of_sector_write(s);
        }
    }
}

static bool sms5001_can_get(void *opaque)
{
    SMS5001State *s = opaque;

    return s->phase == PHASE_READ || s->phase == PHASE_STATUS;
}

static uint8_t sms5001_get(void *opaque)
{
    SMS5001State *s = opaque;
    uint8_t val = 0xff;

    if (s->phase == PHASE_READ) {
        val = s->buffer[s->pos++];
        if (s->pos == s->length) {
            sms5001_next_read(s);
        }
    } else if (s->phase == PHASE_STATUS) {
        val = s->status[s->pos++];
        if (s->pos == s->length) {
            s->phase = PHASE_IDLE;
        }
    }
    return val;
}

const MC68230Ops sms5001_ops = {
    .pins = sms5001_pins,
    .drive = sms5001_drive,
    .can_put = sms5001_can_put,
    .put = sms5001_put,
    .can_get = sms5001_can_get,
    .get = sms5001_get,
};

/* -------- the device -------- */

static int sms5001_set_perm(BlockBackend *blk, Error **errp)
{
    uint64_t perm = BLK_PERM_CONSISTENT_READ;

    if (blk_supports_write_perm(blk)) {
        perm |= BLK_PERM_WRITE;
    }
    return blk_set_perm(blk, perm, BLK_PERM_ALL, errp);
}

static void sms5001_change_cb(void *opaque, bool load, Error **errp)
{
    BlockBackend *blk = opaque;

    if (load) {
        sms5001_set_perm(blk, errp);
    } else {
        blk_set_perm(blk, 0, BLK_PERM_ALL, &error_abort);
    }
}

static const BlockDevOps sms5001_block_ops = {
    .change_media_cb = sms5001_change_cb,
};

static void sms5001_reset(DeviceState *dev)
{
    SMS5001State *s = SMS5001(dev);

    s->phase = PHASE_IDLE;
    s->selected = true;     /* until the 68230 drives the line */
}

static void sms5001_realize(DeviceState *dev, Error **errp)
{
    SMS5001State *s = SMS5001(dev);

    for (int i = 0; i < SMS5001_UNITS; i++) {
        BlockBackend *blk = s->blk[i];

        if (!blk) {
            continue;
        }
        if (blk_is_inserted(blk) && sms5001_set_perm(blk, errp) < 0) {
            return;
        }
        if (i >= 2) {
            blk_set_dev_ops(blk, &sms5001_block_ops, blk);
        }
    }
}

static int sms5001_post_load(void *opaque, int version_id)
{
    SMS5001State *s = opaque;
    uint32_t room = s->phase == PHASE_COMMAND ? SMS5001_COMMAND :
                    s->phase == PHASE_STATUS ? sizeof(s->status) :
                                               SMS5001_SECTOR;

    return s->phase > PHASE_STATUS || s->length > SMS5001_SECTOR ||
           (s->phase == PHASE_STATUS && s->length > room) ||
           (s->phase >= PHASE_COMMAND && s->pos >= room) ? -EINVAL : 0;
}

static const VMStateDescription vmstate_sms5001 = {
    .name = TYPE_SMS5001,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = sms5001_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(phase, SMS5001State),
        VMSTATE_BOOL(selected, SMS5001State),
        VMSTATE_UINT8_ARRAY(command, SMS5001State, SMS5001_COMMAND),
        VMSTATE_UINT8_ARRAY(status, SMS5001State, 2),
        VMSTATE_UINT8_ARRAY(buffer, SMS5001State, SMS5001_SECTOR),
        VMSTATE_UINT32(pos, SMS5001State),
        VMSTATE_UINT32(length, SMS5001State),
        VMSTATE_UINT32(sector, SMS5001State),
        VMSTATE_UINT32(sectors_left, SMS5001State),
        VMSTATE_END_OF_LIST()
    }
};

static const Property sms5001_properties[] = {
    DEFINE_PROP_DRIVE("hd0", SMS5001State, blk[0]),
    DEFINE_PROP_DRIVE("hd1", SMS5001State, blk[1]),
    DEFINE_PROP_DRIVE("fd0", SMS5001State, blk[2]),
    DEFINE_PROP_DRIVE("fd1", SMS5001State, blk[3]),
};

static void sms5001_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = sms5001_realize;
    dc->vmsd = &vmstate_sms5001;
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, sms5001_reset);
    device_class_set_props(dc, sms5001_properties);
    set_bit(DEVICE_CATEGORY_STORAGE, dc->categories);
}

static const TypeInfo sms5001_types[] = {
    {
        .name = TYPE_SMS5001,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(SMS5001State),
        .class_init = sms5001_class_init,
    },
};

DEFINE_TYPES(sms5001_types)
