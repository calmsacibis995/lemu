/*
 * AMD Am79C900 ILACC Ethernet controller
 *
 * Copyright (c) 2027 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_NET_ILACC_H
#define HW_NET_ILACC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_ILACC "ilacc"
OBJECT_DECLARE_SIMPLE_TYPE(IlaccState, ILACC)

/* The MAC address, for the ID PROM of the board */
const uint8_t *ilacc_mac(IlaccState *s);

#endif
