/*
 * Keyboard interface of the Data General AViiON 530
 *
 * Copyright (c) 2027 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_M88K_AVIION_KBD_H
#define HW_M88K_AVIION_KBD_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

/* It has one interrupt, and the board decodes the registers */
#define TYPE_AVIION_KBD "aviion-kbd"
OBJECT_DECLARE_SIMPLE_TYPE(AviionKbdState, AVIION_KBD)

/* "reg" is the offset from fff82800, 0 to 0x20 */
uint8_t aviion_kbd_read(AviionKbdState *s, unsigned reg);
void aviion_kbd_write(AviionKbdState *s, unsigned reg, uint8_t val);

#endif
