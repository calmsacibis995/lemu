/*
 * SMS FT5001 series disk controller, as on the Omnibyte OB68K1A
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_BLOCK_SMS5001_H
#define HW_BLOCK_SMS5001_H

#include "hw/core/sysbus.h"
#include "hw/misc/mc68230.h"
#include "system/block-backend.h"
#include "qom/object.h"

#define TYPE_SMS5001 "sms5001"
OBJECT_DECLARE_SIMPLE_TYPE(SMS5001State, SMS5001)

/* units 0 and 1 are Winchester disks, 2 and 3 are 8-inch floppy drives */
#define SMS5001_UNITS   4
#define SMS5001_COMMAND 6
#define SMS5001_SECTOR  512

struct SMS5001State {
    SysBusDevice parent_obj;

    BlockBackend *blk[SMS5001_UNITS];

    uint8_t phase;
    bool selected;          /* the level of SEL */
    uint8_t command[SMS5001_COMMAND];
    uint8_t status[2];
    uint8_t buffer[SMS5001_SECTOR];
    uint32_t pos, length;   /* in command, status or buffer */
    uint32_t sector, sectors_left;
};

/* For the PI/T: port A has the control lines, port B the data */
extern const MC68230Ops sms5001_ops;

#endif
