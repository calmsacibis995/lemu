/*
 * Signetics SCN2661 enhanced programmable communications interface (EPCI)
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_CHAR_SCN2661_H
#define HW_CHAR_SCN2661_H

#include "hw/core/sysbus.h"
#include "chardev/char-fe.h"
#include "qom/object.h"

#define TYPE_SCN2661 "scn2661"
OBJECT_DECLARE_SIMPLE_TYPE(SCN2661State, SCN2661)

struct SCN2661State {
    SysBusDevice parent_obj;

    CharFrontend chr;
    qemu_irq irq;           /* TxRDY or RxRDY, as boards join the two pins */
    QEMUTimer *tx_timer;    /* the character in the shift register is out */
    QEMUTimer *rx_timer;    /* the line is free for the next character */

    uint8_t mode[2], command;
    bool mode_second;       /* the next access is to mode register 2 */
    uint8_t rx_data, tx_data;
    bool rx_full, rx_break;
    bool tx_full;
};

/* 0 data, 1 status (read) and sync characters (write), 2 mode, 3 command */
uint8_t scn2661_read(SCN2661State *s, unsigned reg);
void scn2661_write(SCN2661State *s, unsigned reg, uint8_t val);

#endif
