/*
 * Sega Dreamcast GD-ROM emulation.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "qemu/osdep.h"
#include "hw/sh4/dreamcast.h"
#include "hw/sh4/dreamcast-internal.h"
#include "hw/core/qdev-properties.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "qemu/module.h"
#include "system/block-backend.h"
#include "system/block-backend-io.h"
#include "system/blockdev.h"
#include "system/memory.h"

#define DC_GDROM_BASE     0x005f7000
#define DC_GDROM_DMA_BASE 0x005f7400
#define GDROM_BUSY        0x18
#define GDROM_DATA        0x80
#define GDROM_REGX        0x84
#define GDROM_STAT        0x8c
#define GDROM_CNTLO       0x90
#define GDROM_CNTHI       0x94
#define GDROM_COND        0x9c
#define GDROM_COND_DATA   0x08

/* ------------------------------------------------------------------ */
/* GD-ROM                                                              */
/* ------------------------------------------------------------------ */

#define TYPE_DREAMCAST_GDROM_DEV "dreamcast-gdrom"

static const TypeInfo dreamcast_gdrom_dev_info[] = {
    {
        .name          = TYPE_DREAMCAST_GDROM_DEV,
        .parent        = TYPE_DEVICE,
        .instance_size = sizeof(DeviceState),
    },
};

DEFINE_TYPES(dreamcast_gdrom_dev_info)

struct DreamcastGdrom {
    MemoryRegion iomem;
    MemoryRegion dma;
    DeviceState *dev;
    DreamcastAsic *asic;
    BlockBackend *blk;
    uint8_t busy;
    uint8_t stat;
    uint8_t cond;
    uint32_t cnt;
    uint8_t cmd[12];
    int cmd_count;
    uint8_t *data;
    size_t data_len;
    size_t data_offset;
    size_t read_count;
    uint32_t dma_reg[0x80 / 4];
};

static void dreamcast_gdrom_free_data(DreamcastGdrom *s)
{
    g_free(s->data);
    s->data = NULL;
    s->data_len = 0;
    s->data_offset = 0;
    s->read_count = 0;
}

static void dreamcast_gdrom_command(DreamcastGdrom *s)
{
    uint32_t sector_nr, sector_count;
    int64_t offset;

    dreamcast_gdrom_free_data(s);
    s->cond &= ~GDROM_COND_DATA;

    switch (s->cmd[0]) {
    case 0x14: /* Read TOC */
        if (s->cnt == 0 || s->cnt == 408) {
            s->cnt = 408;
        }
        s->data_len = s->cnt;
        s->data = g_malloc0(s->data_len);
        memset(s->data, 0xff, s->data_len);
        s->data[0] = 0x10;
        s->data[3] = 0x96;
        s->data[4] = 0x41;
        s->data[7] = 0x4c;
        s->data[99 * 4] = 0x01;
        s->data[99 * 4 + 1] = 0x01;
        s->data[100 * 4] = 0x41;
        s->data[100 * 4 + 1] = 0x02;
        s->data[101 * 4] = 0x61;
        s->data[101 * 4 + 3] = 0x41;
        s->cond |= GDROM_COND_DATA;
        break;

    case 0x30: /* Read sectors */
        sector_nr = ((uint32_t)s->cmd[2] << 16) |
                    ((uint32_t)s->cmd[3] << 8) | s->cmd[4];
        sector_count = ((uint32_t)s->cmd[8] << 16) |
                       ((uint32_t)s->cmd[9] << 8) | s->cmd[10];
        if (s->cnt == 0) {
            s->cnt = 2048 * sector_count;
        }
        if (sector_count == 0 && s->cnt != 0) {
            sector_count = s->cnt / 2048;
        }
        if (s->cnt == 65536) {
            s->cnt = 32768;
        }
        s->data_len = s->cnt;
        if (s->data_len == 0) {
            break;
        }
        s->data = g_malloc0(s->data_len);
        /* The first 150 sectors of a GD-ROM image are the audio lead-in. */
        sector_nr = sector_nr >= 150 ? sector_nr - 150 : 0;
        offset = (int64_t)sector_nr * 2048;
        if (s->blk) {
            int ret = blk_pread(s->blk, offset, s->data_len, s->data, 0);

            if (ret < 0) {
                error_report("dreamcast: GD-ROM read failed: %s",
                             strerror(-ret));
                memset(s->data, 0, s->data_len);
            }
        }
        s->cond |= GDROM_COND_DATA;
        break;

    case 0x70: /* Mount */
        break;

    default:
        break;
    }

    dreamcast_asic_trigger(s->asic, DC_ASIC_GDROM);
}

static uint64_t dreamcast_gdrom_read(void *opaque, hwaddr addr, unsigned size)
{
    DreamcastGdrom *s = opaque;
    uint16_t word = 0xffff;

    switch (addr) {
    case GDROM_BUSY:
        return s->busy;
    case GDROM_DATA:
        if ((s->cond & GDROM_COND_DATA) &&
            s->data_offset + 1 < s->data_len) {
            word = s->data[s->data_offset] |
                   ((uint16_t)s->data[s->data_offset + 1] << 8);
            s->data_offset += 2;
            s->read_count += 2;
            if (s->read_count >= s->cnt) {
                s->read_count = 0;
                if (s->data_offset >= s->data_len) {
                    s->cond &= ~GDROM_COND_DATA;
                } else {
                    s->cnt = s->data_len - s->data_offset;
                }
                dreamcast_asic_trigger(s->asic, DC_ASIC_GDROM);
            }
        }
        return word;
    case GDROM_REGX:
        return 0;
    case 0x88:
        return 0x0b;
    case GDROM_STAT:
        return s->blk ? 0 : 6;
    case GDROM_CNTLO:
        return s->cnt & 0xff;
    case GDROM_CNTHI:
        return (s->cnt >> 8) & 0xff;
    case GDROM_COND:
        return s->cond;
    default:
        return 0;
    }
}

static void dreamcast_gdrom_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    DreamcastGdrom *s = opaque;

    switch (addr) {
    case GDROM_BUSY:
        s->busy &= ~val;
        break;
    case GDROM_DATA:
        if ((s->busy & 0x08) && s->cmd_count < 12) {
            s->cmd[s->cmd_count++] = val & 0xff;
            s->cmd[s->cmd_count++] = (val >> 8) & 0xff;
            if (s->cmd_count == 12) {
                s->busy &= ~0x08;
                dreamcast_gdrom_command(s);
            }
        }
        break;
    case GDROM_CNTLO:
        s->cnt = (s->cnt & 0xff00) | (val & 0xff);
        break;
    case GDROM_CNTHI:
        s->cnt = (s->cnt & 0x00ff) | ((val & 0xff) << 8);
        break;
    case GDROM_COND:
        s->cond = val;
        if (val == 0xa0) {
            s->stat = 0;
            s->busy |= 0x08;
            s->cmd_count = 0;
            dreamcast_gdrom_free_data(s);
            s->cond &= ~GDROM_COND_DATA;
        } else if (val == 0xef) {
            dreamcast_asic_trigger(s->asic, DC_ASIC_GDROM);
        }
        break;
    default:
        break;
    }
}

static const MemoryRegionOps dreamcast_gdrom_ops = {
    .read = dreamcast_gdrom_read,
    .write = dreamcast_gdrom_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static uint64_t dreamcast_gdrom_dma_read(void *opaque, hwaddr addr,
                                         unsigned size)
{
    DreamcastGdrom *s = opaque;

    return s->dma_reg[(addr / 4) & 0x1f];
}

static void dreamcast_gdrom_dma_write(void *opaque, hwaddr addr, uint64_t val,
                                      unsigned size)
{
    DreamcastGdrom *s = opaque;

    s->dma_reg[(addr / 4) & 0x1f] = val;
    if (addr == 0x18 && val != 0 && s->dma_reg[0x0c / 4] == 1 &&
        s->dma_reg[0x14 / 4] == 1 && s->data != NULL) {
        hwaddr dst = s->dma_reg[0x04 / 4] & 0x0fffffff;
        size_t len = MIN(s->dma_reg[0x08 / 4], s->data_len);

        dc_mem_write(dst, s->data, len);
        dreamcast_asic_trigger(s->asic, DC_ASIC_GDROM_DMA);
        s->dma_reg[0x18 / 4] = 0;
    }
}

static const MemoryRegionOps dreamcast_gdrom_dma_ops = {
    .read = dreamcast_gdrom_dma_read,
    .write = dreamcast_gdrom_dma_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
};

DreamcastGdrom *dreamcast_gdrom_init(MemoryRegion *sysmem,
                                     DreamcastAsic *asic,
                                     BlockBackend *blk)
{
    DreamcastGdrom *s = g_new0(DreamcastGdrom, 1);

    s->asic = asic;
    s->blk = blk;
    s->stat = blk ? 0 : 6;
    s->dev = qdev_new(TYPE_DREAMCAST_GDROM_DEV);
    qdev_realize(s->dev, NULL, &error_fatal);
    if (blk && blk_attach_dev(blk, s->dev) < 0) {
        error_report("dreamcast: GD-ROM backend is already in use");
        exit(1);
    }
    memory_region_init_io(&s->iomem, NULL, &dreamcast_gdrom_ops, s,
                          "dreamcast.gdrom", 0x100);
    memory_region_init_io(&s->dma, NULL, &dreamcast_gdrom_dma_ops, s,
                          "dreamcast.gdrom-dma", 0x80);
    memory_region_add_subregion(sysmem, DC_GDROM_BASE, &s->iomem);
    memory_region_add_subregion(sysmem, DC_GDROM_DMA_BASE, &s->dma);
    return s;
}

