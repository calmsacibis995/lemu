/*
 * Sega Dreamcast PROM helpers.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HW_SH4_DREAMCAST_PROM_H
#define HW_SH4_DREAMCAST_PROM_H

#include <stdint.h>

static inline uint16_t dreamcast_trapa_op(uint8_t vector)
{
    return 0xc300 | vector;
}

#endif
