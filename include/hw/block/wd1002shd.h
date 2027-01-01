/*
 * Western Digital WD1002-SHD, a Winchester controller on the SASI bus
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_BLOCK_WD1002SHD_H
#define HW_BLOCK_WD1002SHD_H

#include "hw/core/sysbus.h"
#include "system/block-backend.h"
#include "qom/object.h"

#define TYPE_WD1002SHD "wd1002shd"
OBJECT_DECLARE_SIMPLE_TYPE(WD1002SHDState, WD1002SHD)

#define WD1002SHD_UNITS     2
#define WD1002SHD_COMMAND   6
#define WD1002SHD_SECTOR    512

struct WD1002SHDState {
    SysBusDevice parent_obj;

    BlockBackend *blk[WD1002SHD_UNITS];
    qemu_irq req_out;       /* the level of the REQ line */

    uint8_t phase;
    bool req, ack, sel;     /* true is asserted, which is a low line */
    uint8_t out;            /* what the host has on the data lines */
    uint8_t command[WD1002SHD_COMMAND];
    uint8_t sense, error;
    uint8_t buffer[WD1002SHD_SECTOR];
    uint32_t pos, length;   /* of this phase */
    uint32_t sector, sectors_left;
};

/* The control lines from the controller; all are low when asserted */
#define WD1002SHD_REQ       0x01
#define WD1002SHD_IO        0x02
#define WD1002SHD_CD        0x04
#define WD1002SHD_MSG       0x08
#define WD1002SHD_BUSY      0x10

uint8_t wd1002shd_lines(WD1002SHDState *s);
uint8_t wd1002shd_data(WD1002SHDState *s);
/* The levels from the host: the data lines, then RST, SEL and ACK */
void wd1002shd_drive_data(WD1002SHDState *s, uint8_t levels);
void wd1002shd_drive(WD1002SHDState *s, bool rst, bool sel, bool ack);

#endif
