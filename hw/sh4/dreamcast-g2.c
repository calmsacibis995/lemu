/*
 * Sega Dreamcast G2 bus emulation.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "qemu/osdep.h"
#include "hw/sh4/dreamcast.h"
#include "system/memory.h"

#define DC_G2_MISC_BASE 0x005f7480
#define DC_G2_DMA_BASE  0x005f7800

/* ------------------------------------------------------------------ */
/* G2 bus                                                              */
/* ------------------------------------------------------------------ */

struct DreamcastG2 {
    MemoryRegion misc;
    MemoryRegion extdma;
    uint32_t extdma_reg[0x100 / 4];
    uint32_t misc_reg[0x80 / 4];
};

static uint64_t dreamcast_g2_misc_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    DreamcastG2 *s = opaque;

    return s->misc_reg[(addr / 4) & 0x1f];
}

static void dreamcast_g2_misc_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size)
{
    DreamcastG2 *s = opaque;

    s->misc_reg[(addr / 4) & 0x1f] = val;
}

static const MemoryRegionOps dreamcast_g2_misc_ops = {
    .read = dreamcast_g2_misc_read,
    .write = dreamcast_g2_misc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
};

static uint64_t dreamcast_g2_dma_read(void *opaque, hwaddr addr,
                                      unsigned size)
{
    DreamcastG2 *s = opaque;

    if (addr == 0xbc) {
        return 0x4659404f;
    }
    return s->extdma_reg[(addr / 4) & 0x3f];
}

static void dreamcast_g2_dma_write(void *opaque, hwaddr addr, uint64_t val,
                                   unsigned size)
{
    DreamcastG2 *s = opaque;

    s->extdma_reg[(addr / 4) & 0x3f] = val;
}

static const MemoryRegionOps dreamcast_g2_dma_ops = {
    .read = dreamcast_g2_dma_read,
    .write = dreamcast_g2_dma_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
};

DreamcastG2 *dreamcast_g2_init(MemoryRegion *sysmem)
{
    DreamcastG2 *s = g_new0(DreamcastG2, 1);

    s->extdma_reg[0xbc / 4] = 0x4659404f;
    memory_region_init_io(&s->misc, NULL, &dreamcast_g2_misc_ops, s,
                          "dreamcast.g2-misc", 0x80);
    memory_region_init_io(&s->extdma, NULL, &dreamcast_g2_dma_ops, s,
                          "dreamcast.g2-extdma", 0x100);
    memory_region_add_subregion(sysmem, DC_G2_MISC_BASE, &s->misc);
    memory_region_add_subregion(sysmem, DC_G2_DMA_BASE, &s->extdma);
    return s;
}

