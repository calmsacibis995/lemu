/*
 * Sega Dreamcast machine devices.
 *
 * The register layouts and boot behaviour here are based on GXemul 0.7.0's
 * Dreamcast emulation (Copyright (C) 2006-2021 Anders Gavare), with the
 * register definitions originating from NetBSD and KallistiOS.  This file is
 * distributed under the same 3-clause BSD terms as that code.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef QEMU_HW_DREAMCAST_H
#define QEMU_HW_DREAMCAST_H

#include "qemu/typedefs.h"
#include "qom/object.h"

/* Dreamcast system ASIC events, from NetBSD's sysasicvar.h. */
enum {
    DC_ASIC_RENDER_DONE      = 2,
    DC_ASIC_SCANINT1         = 3, /* PVR VBLANK begin */
    DC_ASIC_SCANINT2         = 4, /* PVR VBLANK end */
    DC_ASIC_VBLANK           = 5, /* PVR HBLANK begin */
    DC_ASIC_OPAQUE_DONE      = 7,
    DC_ASIC_OPAQUE_MOD_DONE  = 8,
    DC_ASIC_TRANS_DONE       = 9,
    DC_ASIC_TRANS_MOD_DONE   = 10,
    DC_ASIC_MAPLE_DMA_DONE   = 12,
    DC_ASIC_MAPLE_ERROR      = 13,
    DC_ASIC_GDROM_DMA        = 14,
    DC_ASIC_SPU_DMA          = 15,
    DC_ASIC_SPU_IRQ          = 17,
    DC_ASIC_PVR_DMA          = 19,
    DC_ASIC_PVR_PT_DONE      = 21,
    DC_ASIC_GDROM            = 32,
    DC_ASIC_AICA             = 33,
    DC_ASIC_8BIT             = 34,
    DC_ASIC_EXT              = 35,
};

typedef struct DreamcastAsic DreamcastAsic;
typedef struct DreamcastG2 DreamcastG2;
typedef struct DreamcastGdrom DreamcastGdrom;
typedef struct DreamcastMaple DreamcastMaple;
typedef struct DreamcastRtc DreamcastRtc;
typedef struct DreamcastPvr DreamcastPvr;
struct SH7750State;

DreamcastAsic *dreamcast_asic_init(MemoryRegion *sysmem, qemu_irq irl);
void dreamcast_asic_trigger(DreamcastAsic *asic, unsigned int event);

DreamcastG2 *dreamcast_g2_init(MemoryRegion *sysmem);
DreamcastRtc *dreamcast_rtc_init(MemoryRegion *sysmem);
DreamcastGdrom *dreamcast_gdrom_init(MemoryRegion *sysmem,
                                     DreamcastAsic *asic,
                                     BlockBackend *blk);
DreamcastMaple *dreamcast_maple_init(MemoryRegion *sysmem,
                                     DreamcastAsic *asic,
                                     QemuConsole *con);

#define TYPE_DREAMCAST_PVR "dreamcast-pvr"
DECLARE_INSTANCE_CHECKER(DreamcastPvr, DREAMCAST_PVR, TYPE_DREAMCAST_PVR)

enum DreamcastPvrRegion {
    DCPVR_REGISTERS,
    DCPVR_VRAM,
    DCPVR_VRAM_ALT,
    DCPVR_VRAM_COPY64,
    DCPVR_VRAM_COPY32,
    DCPVR_TEX64,
    DCPVR_TEX32,
    DCPVR_TA,
    DCPVR_DMA,
    DCPVR_DMA_MORE,
};

DeviceState *dreamcast_pvr_create(DreamcastAsic *asic,
                                  struct SH7750State *sh4);
QemuConsole *dreamcast_pvr_console(DeviceState *dev);

#endif
