/*
 * NCR 53C700 SCSI I/O processor on a big endian system bus
 *
 * Copyright (c) 2027 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_SCSI_NCR53C700_H
#define HW_SCSI_NCR53C700_H

#include "hw/core/sysbus.h"
#include "hw/scsi/ncr53c710.h"
#include "qom/object.h"

#define TYPE_NCR700 "ncr53c700"
OBJECT_DECLARE_SIMPLE_TYPE(NCR700State, NCR700)

struct NCR700State {
    SysBusDevice parent_obj;

    MemoryRegion mmio;
    NCR710State core;
};

#endif
