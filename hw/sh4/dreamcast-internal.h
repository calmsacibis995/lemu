/*
 * Internal interfaces shared by Dreamcast machine devices.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HW_SH4_DREAMCAST_INTERNAL_H
#define HW_SH4_DREAMCAST_INTERNAL_H

#include <stddef.h>
#include "exec/hwaddr.h"

void dc_mem_read(hwaddr addr, void *buf, size_t len);
void dc_mem_write(hwaddr addr, const void *buf, size_t len);

#endif
