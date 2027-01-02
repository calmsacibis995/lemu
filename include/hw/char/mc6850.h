/*
 * Motorola MC6850 asynchronous communications interface adapter (ACIA)
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_CHAR_MC6850_H
#define HW_CHAR_MC6850_H

#include "hw/core/sysbus.h"
#include "chardev/char-fe.h"
#include "qom/object.h"

#define TYPE_MC6850 "mc6850"
OBJECT_DECLARE_SIMPLE_TYPE(MC6850State, MC6850)

struct MC6850State {
    SysBusDevice parent_obj;

    CharFrontend chr;
    qemu_irq irq;
    QEMUTimer *tx_timer;    /* the character in the shift register is out */
    QEMUTimer *rx_timer;    /* the line is free for the next character */

    uint8_t control;
    uint8_t rx_data, tx_data;
    bool rx_full, rx_break;
    bool tx_full;
};

/* Register 0 is control (write) and status (read), register 1 is data */
uint8_t mc6850_read(MC6850State *s, unsigned reg);
void mc6850_write(MC6850State *s, unsigned reg, uint8_t val);

#endif
