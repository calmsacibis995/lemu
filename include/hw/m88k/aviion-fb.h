/*
 * Colour graphics of the Data General AViiON 530
 *
 * Copyright (c) 2027 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_M88K_AVIION_FB_H
#define HW_M88K_AVIION_FB_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

/*
 * MMIO 0 is the frame buffer, from 0x80000000 on. The board decodes the
 * registers, which are words, and calls the two functions below.
 */
#define TYPE_AVIION_FB "aviion-fb"
OBJECT_DECLARE_SIMPLE_TYPE(AviionFBState, AVIION_FB)

/* "reg" is the offset from the base address of the controller, 0 to 0xfc */
uint32_t aviion_fb_read(AviionFBState *s, unsigned reg);
void aviion_fb_write(AviionFBState *s, unsigned reg, uint32_t val);

#endif
