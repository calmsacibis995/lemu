/*
 * Sega Dreamcast machine.
 *
 * Device behaviour is based on GXemul 0.7.0's Dreamcast emulation by
 * Anders Gavare, with register definitions from NetBSD and KallistiOS.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "target/sh4/cpu.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/sh4/dreamcast.h"
#include "hw/sh4/sh.h"
#include "exec/tswap.h"
#include "system/address-spaces.h"
#include "system/block-backend.h"
#include "system/block-backend-io.h"
#include "system/blockdev.h"
#include "system/memory.h"
#include "system/reset.h"
#include "system/runstate.h"
#include "ui/console.h"
#include "hw/display/framebuffer.h"
#include "ui/input.h"
#include "standard-headers/linux/input-event-codes.h"

#define DC_BIOS_SIZE        (2 * MiB)
#define DC_FLASH_SIZE       (128 * KiB)
#define DC_RAM_BASE         0x0c000000
#define DC_RAM_SIZE         (16 * MiB)
#define DC_VRAM_SIZE        (8 * MiB)
#define DC_SOUND_RAM_SIZE   (2 * MiB)
#define DC_SOUND_HACK_SIZE  (6 * MiB)

#define DC_SYSASIC_BASE     0x005f6900
#define DC_G2_MISC_BASE     0x005f7480
#define DC_GDROM_BASE       0x005f7000
#define DC_GDROM_DMA_BASE   0x005f7400
#define DC_G2_DMA_BASE      0x005f7800
#define DC_MAPLE_BASE       0x005f6c00
#define DC_RTC_BASE         0x00710000
#define DC_PVR_REGS_BASE    0x005f8000
#define DC_PVR_DMA_BASE     0x005f6800
#define DC_PVR_DMA_MORE     0x005f7c00
#define DC_VRAM64_BASE      0x04000000
#define DC_VRAM32_BASE      0x05000000
#define DC_TA_BASE          0x10000000

#define DC_ROMFONT_P2       0x80100020
#define DC_MACHINE_ID_P2    0x80000068

#define GDROM_BUSY          0x18
#define GDROM_DATA          0x80
#define GDROM_REGX          0x84
#define GDROM_STAT          0x8c
#define GDROM_CNTLO         0x90
#define GDROM_CNTHI         0x94
#define GDROM_COND          0x9c
#define GDROM_COND_DATA     0x08

#define MAPLE_DEVINFO_SIZE  112
#define MAPLE_CMD_DEVINFO   1
#define MAPLE_RESP_DEVINFO  5
#define MAPLE_RESP_DATATRF  8
#define MAPLE_CMD_GETCOND   9
#define MAPLE_FN_CONTROLLER 0
#define MAPLE_FN_KEYBOARD   6

#define PVRREG_ID           0x00
#define PVRREG_REVISION     0x04
#define PVRREG_RESET        0x08
#define PVRREG_STARTRENDER  0x14
#define PVRREG_DIWMODE      0x44
#define PVRREG_DIWADDRL     0x50
#define PVRREG_DIWSIZE      0x5c
#define PVRREG_SYNCCONF     0xd0
#define PVRREG_DIWCONF      0xe8
#define PVRREG_SYNC_STAT    0x10c
#define DIWCONF_MAGIC       (22 << 16)

#define PVR_SYNC_VPOS_MASK  0x000003ff
#define PVR_SYNC_FIELD_EVEN 0x00000400
#define PVR_SYNC_HBLANK     0x00001000
#define PVR_SYNC_VBLANK     0x00002000

#define TRAPA_REBOOT        17
#define TRAPA_BOOT_CD       16
#define TRAPA_MENU          12

/* Maple function bits as seen by the SH4 after the big-endian wire format. */
#define DC_MAPLE_FN_CONTROLLER 0x01000000U
#define DC_MAPLE_FN_KEYBOARD   0x40000000U

static DreamcastMaple *dc_maple;
static hwaddr dc_boot_pc;
static bool dc_booting_from_cdrom;

static inline uint16_t dc_trapa_op(uint8_t vector)
{
    return 0xc300 | ((uint16_t)vector << 8);
}

static void dc_mem_write(hwaddr addr, const void *buf, size_t len)
{
    address_space_rw(&address_space_memory, addr, MEMTXATTRS_UNSPECIFIED,
                     (void *)buf, len, true);
}

static void dc_mem_read(hwaddr addr, void *buf, size_t len)
{
    address_space_rw(&address_space_memory, addr, MEMTXATTRS_UNSPECIFIED,
                     buf, len, false);
}

static void dc_put16(hwaddr addr, uint16_t val)
{
    uint8_t buf[2];

    stw_le_p(buf, val);
    dc_mem_write(addr, buf, sizeof(buf));
}

static void dc_put32(hwaddr addr, uint32_t val)
{
    uint8_t buf[4];

    stl_le_p(buf, val);
    dc_mem_write(addr, buf, sizeof(buf));
}

/* ------------------------------------------------------------------ */
/* System ASIC                                                         */
/* ------------------------------------------------------------------ */

struct DreamcastAsic {
    MemoryRegion iomem;
    qemu_irq irl;
    uint32_t pending[3];
    uint32_t mask13[3];
    uint32_t mask11[3];
    uint32_t mask9[3];
    int asserted13;
    int asserted11;
    int asserted9;
};

static void dreamcast_asic_update(DreamcastAsic *s)
{
    int a13 = 0, a11 = 0, a9 = 0;
    int i, level;

    for (i = 0; i < 3; i++) {
        a13 |= !!(s->pending[i] & s->mask13[i]);
        a11 |= !!(s->pending[i] & s->mask11[i]);
        a9  |= !!(s->pending[i] & s->mask9[i]);
    }

    if (a13 == s->asserted13 && a11 == s->asserted11 &&
        a9 == s->asserted9) {
        return;
    }
    s->asserted13 = a13;
    s->asserted11 = a11;
    s->asserted9 = a9;

    /*
     * The SH4 external interrupt lines are active low.  sh_intc_set_irl()
     * converts the level on those lines into an exception vector, so
     * presenting 2 gives IRL13 (0x3a0), 4 gives IRL11 (0x360) and 6
     * gives IRL9 (0x320).
     */
    if (a13) {
        level = 2;
    } else if (a11) {
        level = 4;
    } else if (a9) {
        level = 6;
    } else {
        level = 15;
    }
    qemu_set_irq(s->irl, level);
}

void dreamcast_asic_trigger(DreamcastAsic *s, unsigned int event)
{
    if (!s || event >= 96) {
        return;
    }
    s->pending[event / 32] |= 1U << (event % 32);
    dreamcast_asic_update(s);
}

static uint64_t dreamcast_asic_read(void *opaque, hwaddr addr, unsigned size)
{
    DreamcastAsic *s = opaque;
    unsigned int r = (addr / 4) & 3;

    switch (addr) {
    case 0x00:
    case 0x04:
    case 0x08:
        return s->pending[r];
    case 0x10:
    case 0x14:
    case 0x18:
        return s->mask13[r];
    case 0x20:
    case 0x24:
    case 0x28:
        return s->mask11[r];
    case 0x30:
    case 0x34:
    case 0x38:
        return s->mask9[r];
    default:
        return 0;
    }
}

static void dreamcast_asic_write(void *opaque, hwaddr addr, uint64_t val,
                                 unsigned size)
{
    DreamcastAsic *s = opaque;
    unsigned int r = (addr / 4) & 3;

    switch (addr) {
    case 0x00:
    case 0x04:
    case 0x08:
        /* GXemul used bit 32 as a private "set bits" command. */
        if (val & 0x100000000ULL) {
            s->pending[r] |= (uint32_t)val;
        } else {
            s->pending[r] &= ~(uint32_t)val;
        }
        dreamcast_asic_update(s);
        break;
    case 0x10:
    case 0x14:
    case 0x18:
        s->mask13[r] = val;
        dreamcast_asic_update(s);
        break;
    case 0x20:
    case 0x24:
    case 0x28:
        s->mask11[r] = val;
        dreamcast_asic_update(s);
        break;
    case 0x30:
    case 0x34:
    case 0x38:
        s->mask9[r] = val;
        dreamcast_asic_update(s);
        break;
    default:
        break;
    }
}

static const MemoryRegionOps dreamcast_asic_ops = {
    .read = dreamcast_asic_read,
    .write = dreamcast_asic_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

DreamcastAsic *dreamcast_asic_init(MemoryRegion *sysmem, qemu_irq irl)
{
    DreamcastAsic *s = g_new0(DreamcastAsic, 1);

    s->irl = irl;
    memory_region_init_io(&s->iomem, NULL, &dreamcast_asic_ops, s,
                          "dreamcast.asic", 0x100);
    memory_region_add_subregion(sysmem, DC_SYSASIC_BASE, &s->iomem);
    return s;
}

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

/* ------------------------------------------------------------------ */
/* Real-time clock                                                     */
/* ------------------------------------------------------------------ */

struct DreamcastRtc {
    MemoryRegion iomem;
};

static uint64_t dreamcast_rtc_read(void *opaque, hwaddr addr, unsigned size)
{
    uint64_t now = qemu_clock_get_ms(QEMU_CLOCK_REALTIME) / 1000 + 631152000;

    switch (addr) {
    case 0x00:
        return (uint32_t)(now >> 16);
    case 0x04:
        return (uint32_t)now;
    default:
        return 0;
    }
}

static void dreamcast_rtc_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    /* The Dreamcast RTC is read-only from the guest's point of view. */
}

static const MemoryRegionOps dreamcast_rtc_ops = {
    .read = dreamcast_rtc_read,
    .write = dreamcast_rtc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
};

DreamcastRtc *dreamcast_rtc_init(MemoryRegion *sysmem)
{
    DreamcastRtc *s = g_new0(DreamcastRtc, 1);

    memory_region_init_io(&s->iomem, NULL, &dreamcast_rtc_ops, s,
                          "dreamcast.rtc", 0x10);
    memory_region_add_subregion(sysmem, DC_RTC_BASE, &s->iomem);
    return s;
}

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

/* ------------------------------------------------------------------ */
/* Maple bus                                                           */
/* ------------------------------------------------------------------ */

#define TYPE_DREAMCAST_INPUT "dreamcast-input"

typedef struct DreamcastInput {
    DeviceState parent_obj;
} DreamcastInput;

static void dreamcast_input_class_init(ObjectClass *oc, const void *data)
{
}

static const TypeInfo dreamcast_input_info[] = {
    {
        .name          = TYPE_DREAMCAST_INPUT,
        .parent        = TYPE_DEVICE,
        .instance_size = sizeof(DreamcastInput),
        .class_init    = dreamcast_input_class_init,
    },
};

DEFINE_TYPES(dreamcast_input_info)

struct DreamcastMaple {
    MemoryRegion iomem;
    DreamcastAsic *asic;
    QemuInputHandlerState *input;
    DeviceState *input_dev;
    uint32_t dmaaddr;
    uint32_t enable;
    uint32_t timeout;
    uint8_t chars[8192];
    unsigned int char_head, char_tail;
    uint16_t buttons[4096];
    unsigned int button_head, button_tail;
    uint64_t modifiers;
};

static void dreamcast_maple_push_char(DreamcastMaple *s, uint8_t ch)
{
    unsigned int next = (s->char_head + 1) % ARRAY_SIZE(s->chars);

    if (next == s->char_tail) {
        return;
    }
    s->chars[s->char_head] = ch;
    s->char_head = next;
}

static void dreamcast_maple_push_buttons(DreamcastMaple *s, uint16_t mask)
{
    unsigned int next = (s->button_head + 1) % ARRAY_SIZE(s->buttons);

    if (next == s->button_tail) {
        return;
    }
    s->buttons[s->button_head] = mask;
    s->button_head = next;
}

static int dreamcast_maple_get_char(DreamcastMaple *s)
{
    int ch;

    if (s->char_head == s->char_tail) {
        return -1;
    }
    ch = s->chars[s->char_tail];
    s->char_tail = (s->char_tail + 1) % ARRAY_SIZE(s->chars);
    return ch;
}

static uint16_t dreamcast_maple_get_buttons(DreamcastMaple *s)
{
    uint16_t val;

    if (s->button_head == s->button_tail) {
        return 0;
    }
    val = s->buttons[s->button_tail];
    s->button_tail = (s->button_tail + 1) % ARRAY_SIZE(s->buttons);
    return val;
}

static void dreamcast_maple_devinfo(uint8_t *buf, uint32_t func,
                                    uint32_t function_data, const char *name)
{
    memset(buf, 0, MAPLE_DEVINFO_SIZE);
    stl_le_p(buf + 0, func);
    stl_le_p(buf + 4, function_data);
    buf[16] = 0xff;
    strncpy((char *)buf + 18, name, 29);
    stw_le_p(buf + 108, 100);
    stw_le_p(buf + 110, 500);
}

static void dreamcast_maple_write32(hwaddr addr, uint32_t val)
{
    dc_mem_write(addr, (uint8_t *)&val, sizeof(val));
}

static void dreamcast_maple_write_be32(hwaddr addr, uint32_t val)
{
    uint8_t buf[4];

    stl_be_p(buf, val);
    dc_mem_write(addr, buf, sizeof(buf));
}

static void dreamcast_maple_timeout(hwaddr addr)
{
    dreamcast_maple_write32(addr, 0xffffffffU);
}

static void dreamcast_maple_controller_response(DreamcastMaple *s, int port,
                                                 hwaddr addr)
{
    uint32_t header = (MAPLE_RESP_DATATRF << 24) |
                      (((port << 6) | 0x20) << 16) |
                      ((port << 6) << 8) | 3U;
    uint8_t data[8] = { 0, 0, 0, 0, 128, 128, 128, 128 };
    uint16_t buttons = ~dreamcast_maple_get_buttons(s);

    dreamcast_maple_write_be32(addr, header);
    dreamcast_maple_write32(addr + 4, DC_MAPLE_FN_CONTROLLER);
    data[0] = buttons & 0xff;
    data[1] = buttons >> 8;
    dc_mem_write(addr + 8, data, sizeof(data));
}

static uint8_t dreamcast_maple_keycode(int ch, int *shift)
{
    *shift = 0;
    if (ch >= 'a' && ch <= 'z') {
        return 4 + ch - 'a';
    }
    if (ch >= 'A' && ch <= 'Z') {
        *shift = 2;
        return 4 + ch - 'A';
    }
    if (ch >= '1' && ch <= '9') {
        return 0x1e + ch - '1';
    }
    if (ch >= 1 && ch <= 26) {
        *shift = 1;
        return 4 + ch - 1;
    }
    switch (ch) {
    case '0': return 0x27;
    case '\r':
    case '\n': return 0x28;
    case 27: return 0x29;
    case '\b': return 0x2a;
    case '\t': return 0x2b;
    case ' ': return 0x2c;
    case '-': return 0x2d;
    case '=': return 0x2e;
    case '[': return 0x2f;
    case '\\': return 0x31;
    case ']': return 0x32;
    case ';': return 0x33;
    case ':': return 0x34;
    case ',': return 0x36;
    case '.': return 0x37;
    case '/': return 0x38;
    case '+': return 0x57;
    case '!': *shift = 2; return 0x1e;
    case '@': *shift = 2; return 0x1f;
    case '#': *shift = 2; return 0x20;
    case '$': *shift = 2; return 0x21;
    case '%': *shift = 2; return 0x22;
    case '^': *shift = 2; return 0x23;
    case '&': *shift = 2; return 0x24;
    case '*': *shift = 2; return 0x25;
    case '(': *shift = 2; return 0x26;
    case ')': *shift = 2; return 0x27;
    case '_': *shift = 2; return 0x2d;
    case '|': *shift = 2; return 0x31;
    case '{': *shift = 2; return 0x2f;
    case '}': *shift = 2; return 0x32;
    case '"': *shift = 2; return 0x1f;
    case '<': *shift = 2; return 0x36;
    case '>': *shift = 2; return 0x37;
    case '?': *shift = 2; return 0x38;
    default: return 0;
    }
}

static void dreamcast_maple_keyboard_response(DreamcastMaple *s, int port,
                                               hwaddr addr)
{
    uint32_t header = (MAPLE_RESP_DATATRF << 24) |
                      (((port << 6) | 0x20) << 16) |
                      ((port << 6) << 8) | 3U;
    uint8_t data[8] = { 0 };
    int ch = dreamcast_maple_get_char(s);
    int shift = 0;

    dreamcast_maple_write_be32(addr, header);
    dreamcast_maple_write32(addr + 4, DC_MAPLE_FN_KEYBOARD);
    if (ch >= 0) {
        data[2] = dreamcast_maple_keycode(ch, &shift);
        data[0] = shift;
    }
    dc_mem_write(addr + 8, data, sizeof(data));
}

static void dreamcast_maple_dma(DreamcastMaple *s)
{
    uint32_t addr = s->dmaaddr;
    uint32_t receive_addr;
    uint8_t buf[16];

    if (!s->enable) {
        return;
    }

    for (;;) {
        int port, last, cmd, datalen;
        uint32_t cond;

        dc_mem_read(addr, buf, 8);
        port = buf[2];
        last = buf[3] & 0x80;
        receive_addr = lduw_le_p(buf + 4) | (lduw_le_p(buf + 6) << 16);
        addr += 8;

        dc_mem_read(addr, buf, 4);
        cmd = buf[0];
        datalen = buf[3];
        addr += 4;

        if (port > 3 || (receive_addr & 0xe000001f)) {
            break;
        }

        switch (cmd) {
        case MAPLE_CMD_DEVINFO:
            if (port == 0 || port == 2) {
                uint8_t devinfo[MAPLE_DEVINFO_SIZE];
                uint32_t resp = (MAPLE_RESP_DEVINFO << 24) |
                                (((port << 6) | 0x20) << 16) |
                                ((port << 6) << 8) |
                                (MAPLE_DEVINFO_SIZE / 4);

                if (port == 0) {
                    dreamcast_maple_devinfo(devinfo, DC_MAPLE_FN_CONTROLLER,
                                            0xfe060f00, "Dreamcast Controller");
                } else {
                    dreamcast_maple_devinfo(devinfo, DC_MAPLE_FN_KEYBOARD,
                                            2, "Keyboard");
                }
                dreamcast_maple_write_be32(receive_addr, resp);
                dc_mem_write(receive_addr + 4, devinfo,
                                          sizeof(devinfo));
            } else {
                dreamcast_maple_timeout(receive_addr);
            }
            break;

        case MAPLE_CMD_GETCOND:
            dc_mem_read(addr, buf, 4);
            cond = ldl_le_p(buf);
            if (cond & DC_MAPLE_FN_CONTROLLER) {
                dreamcast_maple_controller_response(s, port, receive_addr);
            } else if (cond & DC_MAPLE_FN_KEYBOARD) {
                dreamcast_maple_keyboard_response(s, port, receive_addr);
            } else {
                dreamcast_maple_timeout(receive_addr);
            }
            break;

        default:
            dreamcast_maple_timeout(receive_addr);
            break;
        }

        addr += datalen * 4;
        if (last) {
            break;
        }
    }

    s->dmaaddr = addr;
    dreamcast_asic_trigger(s->asic, DC_ASIC_MAPLE_DMA_DONE);
}

static uint64_t dreamcast_maple_read(void *opaque, hwaddr addr, unsigned size)
{
    DreamcastMaple *s = opaque;

    switch (addr) {
    case 0x04:
        return s->dmaaddr;
    case 0x14:
        return s->enable;
    case 0x18:
        return 0;
    case 0x80:
        return s->timeout << 16;
    default:
        return 0;
    }
}

static void dreamcast_maple_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    DreamcastMaple *s = opaque;

    switch (addr) {
    case 0x04:
        s->dmaaddr = val;
        break;
    case 0x14:
        s->enable = val;
        break;
    case 0x18:
        if (val == 1) {
            dreamcast_maple_dma(s);
        }
        break;
    case 0x80:
        s->timeout = (val >> 16) & 0xffff;
        break;
    case 0x8c:
        if (val == 0x6155404f || val == 0x61557f00) {
            s->enable = 0;
        }
        break;
    default:
        break;
    }
}

static const MemoryRegionOps dreamcast_maple_ops = {
    .read = dreamcast_maple_read,
    .write = dreamcast_maple_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
};

static int dreamcast_linux_key_to_ascii(unsigned int key, uint64_t modifiers)
{
    int shift = !!(modifiers & ((1ULL << 42) | (1ULL << 54)));
    int ch;

    if (key >= KEY_A && key <= KEY_Z) {
        ch = 'a' + key - KEY_A;
    } else if (key >= KEY_1 && key <= KEY_9) {
        ch = '1' + key - KEY_1;
    } else if (key >= KEY_0 && key <= KEY_0) {
        ch = '0';
    } else {
        switch (key) {
        case KEY_SPACE: ch = ' '; break;
        case KEY_ENTER: ch = '\n'; break;
        case KEY_BACKSPACE: ch = '\b'; break;
        case KEY_TAB: ch = '\t'; break;
        case KEY_ESC: ch = 27; break;
        case KEY_MINUS: ch = '-'; break;
        case KEY_EQUAL: ch = '='; break;
        case KEY_LEFTBRACE: ch = '['; break;
        case KEY_RIGHTBRACE: ch = ']'; break;
        case KEY_SEMICOLON: ch = ';'; break;
        case KEY_APOSTROPHE: ch = '\''; break;
        case KEY_COMMA: ch = ','; break;
        case KEY_DOT: ch = '.'; break;
        case KEY_SLASH: ch = '/'; break;
        default: return -1;
        }
    }
    return shift ? toupper(ch) : ch;
}

static void dreamcast_maple_input_event(DeviceState *dev, QemuConsole *src,
                                        QemuInputEvent *evt)
{
    DreamcastMaple *s = dc_maple;
    unsigned int key;
    uint16_t bits = 0;

    if (!s || evt->type != INPUT_EVENT_KIND_KEY) {
        return;
    }
    key = evt->key.key;
    if (key < 64) {
        if (evt->key.down) {
            s->modifiers |= 1ULL << key;
        } else {
            s->modifiers &= ~(1ULL << key);
        }
    }
    if (!evt->key.down) {
        return;
    }

    if (evt->key.down) {
        int ch = dreamcast_linux_key_to_ascii(key, s->modifiers);

        if (ch >= 0) {
            dreamcast_maple_push_char(s, ch);
        }
    }

    switch (key) {
    case KEY_A: bits = 0x0004; break; /* A button */
    case KEY_B: bits = 0x0002; break; /* B button */
    case KEY_C: bits = 0x0001; break; /* C button */
    case KEY_D: bits = 0x0800; break; /* D button */
    case KEY_X: bits = 0x0400; break; /* X button */
    case KEY_Y: bits = 0x0200; break; /* Y button */
    case KEY_Z: bits = 0x0100; break; /* Z button */
    case KEY_S: bits = 0x0008; break; /* Start */
    case KEY_8: bits = 0x0010; break; /* up */
    case KEY_2: bits = 0x0020; break; /* down */
    case KEY_4: bits = 0x0040; break; /* left */
    case KEY_6: bits = 0x0080; break; /* right */
    default: break;
    }
    if (bits) {
        dreamcast_maple_push_buttons(s, bits);
    }
}

static const QemuInputHandler dreamcast_maple_input_handler = {
    .name  = "Dreamcast Maple",
    .mask  = INPUT_EVENT_MASK_KEY,
    .event = dreamcast_maple_input_event,
};

DreamcastMaple *dreamcast_maple_init(MemoryRegion *sysmem,
                                     DreamcastAsic *asic,
                                     QemuConsole *con)
{
    DreamcastMaple *s = g_new0(DreamcastMaple, 1);

    s->asic = asic;
    dc_maple = s;
    memory_region_init_io(&s->iomem, NULL, &dreamcast_maple_ops, s,
                          "dreamcast.maple", 0x100);
    memory_region_add_subregion(sysmem, DC_MAPLE_BASE, &s->iomem);

    s->input_dev = qdev_new(TYPE_DREAMCAST_INPUT);
    s->input_dev->id = g_strdup("dreamcast-maple");
    s->input = qemu_input_handler_register(s->input_dev,
                                           &dreamcast_maple_input_handler);
    if (con) {
        qemu_input_handler_bind(s->input, "dreamcast-pvr", 0, &error_abort);
    }
    return s;
}

/* ------------------------------------------------------------------ */
/* PowerVR2 scanout                                                    */
/* ------------------------------------------------------------------ */

struct DreamcastPvr {
    SysBusDevice parent_obj;
    MemoryRegion regs;
    MemoryRegion vram;
    MemoryRegion vram_alias;
    MemoryRegion vram_copy64;
    MemoryRegion vram_copy32;
    MemoryRegion ta;
    MemoryRegion dma;
    MemoryRegion dma_more;
    MemoryRegionSection fbsection;
    QemuConsole *con;
    QEMUTimer *vblank_timer;
    DreamcastAsic *asic;
    uint32_t reg[0x2000 / 4];
    uint32_t dma_reg[0x100 / 4];
    uint32_t dma_more_reg[0x100 / 4];
    int xsize;
    int ysize;
    int bpp;
    int pixelmode;
    bool invalidate;
};

static void dreamcast_pvr_update_geometry(DreamcastPvr *s)
{
    uint32_t size = s->reg[PVRREG_DIWSIZE / 4];
    uint32_t mode = s->reg[PVRREG_DIWMODE / 4];
    int old_x = s->xsize, old_y = s->ysize, old_bpp = s->bpp;

    s->pixelmode = (mode >> 2) & 3;
    switch (s->pixelmode) {
    case 0:
    case 1: s->bpp = 2; break;
    case 2: s->bpp = 3; break;
    default: s->bpp = 4; break;
    }
    s->xsize = (((size & 0x3ff) + 1) * 4) / s->bpp;
    s->ysize = ((size >> 10) & 0x3ff) + 1;
    if (mode & 2) {
        s->ysize /= 2;
    }
    s->xsize = MAX(1, MIN(s->xsize, 1024));
    s->ysize = MAX(1, MIN(s->ysize, 768));

    if (s->xsize != old_x || s->ysize != old_y || s->bpp != old_bpp) {
        s->invalidate = true;
        if (s->con) {
            qemu_console_resize(s->con, s->xsize, s->ysize);
        }
    }
}

static void dreamcast_pvr_draw555(void *opaque, uint8_t *dst,
                                  const uint8_t *src, int width, int pitch)
{
    uint32_t *out = (uint32_t *)dst;
    int i;

    for (i = 0; i < width; i++) {
        uint16_t c = lduw_le_p(src + i * 2);
        uint32_t r = (c >> 10) & 0x1f;
        uint32_t g = (c >> 5) & 0x1f;
        uint32_t b = c & 0x1f;

        out[i] = 0xff000000u | ((r << 3) | (r >> 2)) << 16 |
                 (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
    }
}

static void dreamcast_pvr_draw565(void *opaque, uint8_t *dst,
                                  const uint8_t *src, int width, int pitch)
{
    uint32_t *out = (uint32_t *)dst;
    int i;

    for (i = 0; i < width; i++) {
        uint16_t c = lduw_le_p(src + i * 2);
        uint32_t r = (c >> 11) & 0x1f;
        uint32_t g = (c >> 5) & 0x3f;
        uint32_t b = c & 0x1f;

        out[i] = 0xff000000u | ((r << 3) | (r >> 2)) << 16 |
                 (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
    }
}

static void dreamcast_pvr_draw888(void *opaque, uint8_t *dst,
                                  const uint8_t *src, int width, int pitch)
{
    uint32_t *out = (uint32_t *)dst;
    int i;

    for (i = 0; i < width; i++) {
        uint8_t r = src[i * 3 + 2];
        uint8_t g = src[i * 3 + 1];
        uint8_t b = src[i * 3];

        out[i] = 0xff000000u | (r << 16) | (g << 8) | b;
    }
}

static void dreamcast_pvr_draw0888(void *opaque, uint8_t *dst,
                                   const uint8_t *src, int width, int pitch)
{
    uint32_t *out = (uint32_t *)dst;
    int i;

    for (i = 0; i < width; i++) {
        uint8_t r = src[i * 4 + 2];
        uint8_t g = src[i * 4 + 1];
        uint8_t b = src[i * 4];

        out[i] = 0xff000000u | (r << 16) | (g << 8) | b;
    }
}

static bool dreamcast_pvr_update(void *opaque)
{
    DreamcastPvr *s = opaque;
    DisplaySurface *surface;
    drawfn draw;
    hwaddr base;
    int stride, first = 0, last = 0;

    if (!s->con || s->xsize <= 0 || s->ysize <= 0) {
        return true;
    }
    surface = qemu_console_surface(s->con);
    if (!surface) {
        return true;
    }

    base = s->reg[PVRREG_DIWADDRL / 4] & (DC_VRAM_SIZE - 1);
    stride = s->xsize * s->bpp;
    if (base + stride * s->ysize > DC_VRAM_SIZE) {
        int rows = (DC_VRAM_SIZE - base) / stride;

        if (rows <= 0) {
            return true;
        }
        s->ysize = rows;
    }

    switch (s->pixelmode) {
    case 0: draw = dreamcast_pvr_draw555; break;
    case 1: draw = dreamcast_pvr_draw565; break;
    case 2: draw = dreamcast_pvr_draw888; break;
    default: draw = dreamcast_pvr_draw0888; break;
    }

    if (s->invalidate) {
        framebuffer_update_memory_section(&s->fbsection, &s->vram, base,
                                          s->ysize, stride);
    }
    framebuffer_update_display(surface, &s->fbsection, s->xsize, s->ysize,
                               stride, s->xsize * 4, 0, s->invalidate, draw,
                               s, &first, &last);
    s->invalidate = false;
    if (first >= 0) {
        qemu_console_update(s->con, 0, first, s->xsize, last - first + 1);
    }
    return true;
}

static void dreamcast_pvr_invalidate(void *opaque)
{
    DreamcastPvr *s = opaque;

    s->invalidate = true;
}

static const GraphicHwOps dreamcast_pvr_ops = {
    .invalidate = dreamcast_pvr_invalidate,
    .gfx_update = dreamcast_pvr_update,
};

static void dreamcast_pvr_vblank(void *opaque)
{
    DreamcastPvr *s = opaque;

    timer_mod(s->vblank_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + NANOSECONDS_PER_SECOND / 60);
    dreamcast_asic_trigger(s->asic, DC_ASIC_VBLANK);
    dreamcast_asic_trigger(s->asic, DC_ASIC_SCANINT1);
    dreamcast_asic_trigger(s->asic, DC_ASIC_SCANINT2);
    qemu_console_hw_invalidate(s->con);
}

static uint32_t dreamcast_pvr_sync_stat(DreamcastPvr *s)
{
    uint64_t frame = NANOSECONDS_PER_SECOND / 60;
    uint64_t line = frame / 263;
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t phase = now % frame;
    uint32_t vpos = phase / line;
    uint32_t ret = s->reg[PVRREG_SYNC_STAT / 4] & ~0x3fff;

    ret |= vpos & PVR_SYNC_VPOS_MASK;
    if ((now / frame) & 1) {
        ret |= PVR_SYNC_FIELD_EVEN;
    }
    if (phase % line < line / 6) {
        ret |= PVR_SYNC_HBLANK;
    }
    if (vpos < 3) {
        ret |= PVR_SYNC_VBLANK;
    }
    return ret;
}

static uint64_t dreamcast_pvr_read(void *opaque, hwaddr addr, unsigned size)
{
    DreamcastPvr *s = opaque;

    switch (addr) {
    case PVRREG_ID:
        return 0x17fd11db;
    case PVRREG_REVISION:
        return 0x00000011;
    case PVRREG_SYNC_STAT:
        return dreamcast_pvr_sync_stat(s);
    default:
        return s->reg[addr / 4];
    }
}

static void dreamcast_pvr_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    DreamcastPvr *s = opaque;

    switch (addr) {
    case PVRREG_RESET:
        s->reg[PVRREG_DIWCONF / 4] = DIWCONF_MAGIC;
        s->reg[PVRREG_RESET / 4] = 0;
        dreamcast_pvr_update_geometry(s);
        return;
    case PVRREG_STARTRENDER:
        dreamcast_asic_trigger(s->asic, DC_ASIC_RENDER_DONE);
        return;
    default:
        s->reg[addr / 4] = val;
        if (addr == PVRREG_DIWMODE || addr == PVRREG_DIWSIZE) {
            dreamcast_pvr_update_geometry(s);
        }
        break;
    }
}

static const MemoryRegionOps dreamcast_pvr_ops_mmio = {
    .read = dreamcast_pvr_read,
    .write = dreamcast_pvr_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
};

static uint64_t dreamcast_pvr_dma_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    DreamcastPvr *s = opaque;

    return s->dma_reg[(addr / 4) & 0x3f];
}

static void dreamcast_pvr_dma_common_write(DreamcastPvr *s, uint32_t *regs,
                                           hwaddr addr, uint64_t val)
{
    regs[(addr / 4) & 0x3f] = val;
    if (addr == 0x18 && val != 0) {
        dreamcast_asic_trigger(s->asic, DC_ASIC_PVR_DMA);
        regs[(addr / 4) & 0x3f] = 0;
    }
}

static void dreamcast_pvr_dma_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size)
{
    DreamcastPvr *s = opaque;

    dreamcast_pvr_dma_common_write(s, s->dma_reg, addr, val);
}

static void dreamcast_pvr_dma_more_write(void *opaque, hwaddr addr,
                                         uint64_t val, unsigned size)
{
    DreamcastPvr *s = opaque;

    dreamcast_pvr_dma_common_write(s, s->dma_more_reg, addr, val);
}

static const MemoryRegionOps dreamcast_pvr_dma_ops = {
    .read = dreamcast_pvr_dma_read,
    .write = dreamcast_pvr_dma_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
};

static const MemoryRegionOps dreamcast_pvr_dma_more_ops = {
    .read = dreamcast_pvr_dma_read,
    .write = dreamcast_pvr_dma_more_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
};

static void dreamcast_pvr_realize(DeviceState *dev, Error **errp)
{
    DreamcastPvr *s = DREAMCAST_PVR(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    memory_region_init_io(&s->regs, OBJECT(dev), &dreamcast_pvr_ops_mmio, s,
                          "dreamcast.pvr-regs", 0x2000);
    memory_region_init_ram(&s->vram, OBJECT(dev), "dreamcast.vram",
                           DC_VRAM_SIZE, errp);
    if (*errp) {
        return;
    }
    memory_region_set_log(&s->vram, true, DIRTY_MEMORY_VGA);
    memory_region_init_alias(&s->vram_alias, OBJECT(dev), "dreamcast.vram-alt",
                             &s->vram, 0, DC_VRAM_SIZE);
    memory_region_init_alias(&s->vram_copy64, OBJECT(dev),
                             "dreamcast.vram-copy64", &s->vram, 0,
                             DC_VRAM_SIZE);
    memory_region_init_alias(&s->vram_copy32, OBJECT(dev),
                             "dreamcast.vram-copy32", &s->vram, 0,
                             DC_VRAM_SIZE);
    memory_region_init_ram(&s->ta, OBJECT(dev), "dreamcast.ta", 8 * MiB, errp);
    if (*errp) {
        return;
    }
    memory_region_init_io(&s->dma, OBJECT(dev), &dreamcast_pvr_dma_ops, s,
                          "dreamcast.pvr-dma", 0x100);
    memory_region_init_io(&s->dma_more, OBJECT(dev),
                          &dreamcast_pvr_dma_more_ops, s,
                          "dreamcast.pvr-dma-more", 0x100);

    sysbus_init_mmio(sbd, &s->regs);
    sysbus_init_mmio(sbd, &s->vram);
    sysbus_init_mmio(sbd, &s->vram_alias);
    sysbus_init_mmio(sbd, &s->vram_copy64);
    sysbus_init_mmio(sbd, &s->vram_copy32);
    sysbus_init_mmio(sbd, &s->ta);
    sysbus_init_mmio(sbd, &s->dma);
    sysbus_init_mmio(sbd, &s->dma_more);

    s->reg[PVRREG_DIWCONF / 4] = DIWCONF_MAGIC;
    s->reg[PVRREG_DIWSIZE / 4] = 319 | (479 << 10);
    s->reg[PVRREG_DIWMODE / 4] = 1 << 2;
    dreamcast_pvr_update_geometry(s);

    s->con = qemu_graphic_console_create(dev, 0, &dreamcast_pvr_ops, s);
    qemu_console_resize(s->con, s->xsize, s->ysize);
    s->invalidate = true;
    s->vblank_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dreamcast_pvr_vblank, s);
    timer_mod(s->vblank_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + NANOSECONDS_PER_SECOND / 60);
}

static void dreamcast_pvr_unrealize(DeviceState *dev)
{
    DreamcastPvr *s = DREAMCAST_PVR(dev);

    if (s->vblank_timer) {
        timer_del(s->vblank_timer);
        timer_free(s->vblank_timer);
        s->vblank_timer = NULL;
    }
    if (s->con) {
        qemu_graphic_console_close(s->con);
        s->con = NULL;
    }
}

static void dreamcast_pvr_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = dreamcast_pvr_realize;
    dc->unrealize = dreamcast_pvr_unrealize;
    dc->desc = "Dreamcast PowerVR2";
}

static const TypeInfo dreamcast_pvr_info[] = {
    {
        .name          = TYPE_DREAMCAST_PVR,
        .parent        = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(DreamcastPvr),
        .class_init    = dreamcast_pvr_class_init,
    },
};

DEFINE_TYPES(dreamcast_pvr_info)

DeviceState *dreamcast_pvr_create(DreamcastAsic *asic)
{
    DeviceState *dev = qdev_new(TYPE_DREAMCAST_PVR);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    dev->id = g_strdup("dreamcast-pvr");
    DREAMCAST_PVR(dev)->asic = asic;
    sysbus_realize_and_unref(sbd, &error_fatal);
    sysbus_mmio_map(sbd, DCPVR_REGISTERS, DC_PVR_REGS_BASE);
    sysbus_mmio_map(sbd, DCPVR_VRAM, DC_VRAM32_BASE);
    sysbus_mmio_map(sbd, DCPVR_VRAM_ALT, DC_VRAM64_BASE);
    sysbus_mmio_map(sbd, DCPVR_VRAM_COPY64, 0x06000000);
    sysbus_mmio_map(sbd, DCPVR_VRAM_COPY32, 0x07000000);
    sysbus_mmio_map(sbd, DCPVR_TA, DC_TA_BASE);
    sysbus_mmio_map(sbd, DCPVR_DMA, DC_PVR_DMA_BASE);
    sysbus_mmio_map(sbd, DCPVR_DMA_MORE, DC_PVR_DMA_MORE);
    return dev;
}

QemuConsole *dreamcast_pvr_console(DeviceState *dev)
{
    return DREAMCAST_PVR(dev)->con;
}

/* ------------------------------------------------------------------ */
/* PROM shim and machine                                               */
/* ------------------------------------------------------------------ */

static void dreamcast_prom_setup(void)
{
    int i;

    /* Syscall vectors point into a row of TRAPA stubs in main RAM. */
    for (i = 0; i < 0x50; i += 4) {
        dc_put32(DC_RAM_BASE + 0xb0 + i, 0x8c000100 + i);
        dc_put16(DC_RAM_BASE + 0x100 + i, dc_trapa_op(i / 4));
    }

    /* Jump to 0xa0000000 reboots/shuts down the machine. */
    dc_put16(0x00000000, dc_trapa_op(TRAPA_REBOOT));
    dc_put32(DC_RAM_BASE + 0x68, 0);
    dc_put32(DC_MACHINE_ID_P2 & 0x1fffffff, 0);
    dc_put32((DC_MACHINE_ID_P2 & 0x1fffffff) + 4, 0);

    /* A crude ROM font: enough for the glyph-vector syscall to succeed. */
    for (i = 0; i < 288 * 36 / 2; i++) {
        dc_put16((DC_ROMFONT_P2 & 0x1fffffff) + i * 2,
                 (uint16_t)((i * 1103515245u + 12345u) >> 16));
    }
}

/*
 * SH4 privileged mode can bank registers r0-r7.  PROM callers run in that
 * mode, so syscall arguments and results have to use the banked view.
 */
static unsigned int dreamcast_reg_bank(CPUSH4State *env)
{
    uint32_t sr = cpu_read_sr(env);

    return (sr & ((1u << SR_MD) | (1u << SR_RB))) ==
           ((1u << SR_MD) | (1u << SR_RB)) ? 0x10 : 0;
}

static bool dreamcast_prom_trapa(CPUSH4State *env, uint32_t tra)
{
    unsigned int vector = tra & 0xff;
    unsigned int bank = dreamcast_reg_bank(env);
    uint32_t *r0 = &env->gregs[0 ^ bank];
    uint32_t r1 = env->gregs[1 ^ bank];
    uint32_t r6 = env->gregs[6 ^ bank];
    uint32_t r7 = env->gregs[7 ^ bank];

    switch (vector) {
    case 0: /* SYSINFO */
        switch (r7) {
        case 0: /* SYSINFO_INIT */
            break;
        case 3: /* SYSINFO_ID */
            *r0 = DC_MACHINE_ID_P2;
            break;
        default:
            *r0 = 0xffffffffu;
            break;
        }
        break;

    case 1: /* ROMFONT */
        if (r1 != 0) {
            return false;
        }
        *r0 = DC_ROMFONT_P2;
        break;

    case 2: /* FLASHROM */
        *r0 = 0xffffffffu;
        break;

    case 3: /* GDROM emulation */
        if (r6 != 0) {
            return false;
        }
        switch (r7) {
        case 0: /* GDROM_SEND_COMMAND */
            *r0 = 0xffffffffu;
            break;
        case 1: /* GDROM_CHECK_COMMAND */
            *r0 = 0;
            break;
        case 3: /* GDROM_INIT */
            *r0 = 0;
            break;
        case 2: /* GDROM_MAINLOOP */
        case 4: /* GDROM_CHECK_DRIVE */
            /* GXemul leaves r0 alone for these. */
            break;
        default:
            *r0 = 0xffffffffu;
            break;
        }
        break;

    case TRAPA_MENU:
        if (dc_booting_from_cdrom) {
            dc_booting_from_cdrom = false;
            env->pc = 0x8c00b800;
            return true;
        }
        env->pc -= 2;
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        return true;

    case TRAPA_BOOT_CD:
        dc_booting_from_cdrom = true;
        env->pc = 0x8c008300;
        return true;

    case TRAPA_REBOOT:
        env->pc -= 2;
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        return true;

    default:
        return false;
    }

    env->pc = env->pr;
    return true;
}

static void dreamcast_cpu_reset(void *opaque)
{
    SuperHCPU *cpu = opaque;
    CPUSH4State *env = &cpu->env;

    env->pc = dc_boot_pc | 0xa0000000;
    cpu_write_sr(env, (1u << SR_MD) | (1u << SR_RB) | (1u << SR_BL) |
                      (0xfu << 4));
    env->pr = 0x8c000130;
    env->vbr = 0;
    env->gbr = 0;
    env->gregs[15] = 0x8c000000 + DC_RAM_SIZE - 4;
}

static void dreamcast_add_ram(MemoryRegion *sysmem, MemoryRegion *region,
                              const char *name, hwaddr addr, uint64_t size)
{
    memory_region_init_ram(region, NULL, name, size, &error_fatal);
    memory_region_add_subregion(sysmem, addr, region);
}

static void dreamcast_init(MachineState *machine)
{
    MemoryRegion *sysmem = get_system_memory();
    MemoryRegion *bootrom, *flash, *sound_ram, *sound_hack, *ram, *ram_mirror;
    MemoryRegion *g2_modem, *spu_regs, *spu_ext1, *spu_ext2, *spu_ext3;
    MemoryRegion *ta_extra;
    DeviceState *pvr;
    SuperHCPU *cpu;
    DreamcastAsic *asic;
    struct SH7750State *sh4;
    DriveInfo *dinfo;
    BlockBackend *gdrom_blk = NULL;
    uint8_t ip_bin[32 * 1024];

    cpu = SUPERH_CPU(cpu_create(machine->cpu_type));
    sh4_trapa_hook = dreamcast_prom_trapa;

    bootrom = g_new(MemoryRegion, 1);
    flash = g_new(MemoryRegion, 1);
    sound_ram = g_new(MemoryRegion, 1);
    sound_hack = g_new(MemoryRegion, 1);
    ram = g_new(MemoryRegion, 1);
    ram_mirror = g_new(MemoryRegion, 1);
    g2_modem = g_new(MemoryRegion, 1);
    spu_regs = g_new(MemoryRegion, 1);
    spu_ext1 = g_new(MemoryRegion, 1);
    spu_ext2 = g_new(MemoryRegion, 1);
    spu_ext3 = g_new(MemoryRegion, 1);
    ta_extra = g_new(MemoryRegion, 1);

    dreamcast_add_ram(sysmem, bootrom, "dreamcast.bootrom", 0, DC_BIOS_SIZE);
    dreamcast_add_ram(sysmem, flash, "dreamcast.flash", 0x00200000,
                      DC_FLASH_SIZE);
    dreamcast_add_ram(sysmem, g2_modem, "dreamcast.g2-modem", 0x00600004, 4);
    dreamcast_add_ram(sysmem, spu_regs, "dreamcast.spu-regs", 0x00700000,
                      0x2800);
    dreamcast_add_ram(sysmem, spu_ext1, "dreamcast.spu-ext1", 0x00702800,
                      0x100);
    dreamcast_add_ram(sysmem, spu_ext2, "dreamcast.spu-ext2", 0x00702c00, 4);
    dreamcast_add_ram(sysmem, spu_ext3, "dreamcast.spu-ext3", 0x00703000,
                      0x2000);
    dreamcast_add_ram(sysmem, sound_ram, "dreamcast.sound-ram", 0x00800000,
                      DC_SOUND_RAM_SIZE);
    dreamcast_add_ram(sysmem, sound_hack, "dreamcast.sound-hack", 0x00a00000,
                      DC_SOUND_HACK_SIZE);
    memory_region_init_ram(ram, NULL, "dreamcast.ram", DC_RAM_SIZE,
                           &error_fatal);
    memory_region_add_subregion(sysmem, DC_RAM_BASE, ram);
    memory_region_init_alias(ram_mirror, NULL, "dreamcast.ram-mirror", ram,
                             0, DC_RAM_SIZE);
    memory_region_add_subregion(sysmem, 0x0e000000, ram_mirror);
    dreamcast_add_ram(sysmem, ta_extra, "dreamcast.ta-extra", 0x10800000,
                      24 * MiB);

    sh4 = sh7750_init(cpu, sysmem);
    /*
     * KOS's cable-select probe relies on port A behaving the way it does on a
     * Dreamcast.  GXemul forces the low two PDTRA bits during the probe and
     * reports VGA on bits 8 and 9; do the same here.
     */
    sh7750_set_dreamcast_quirks(sh4);
    asic = dreamcast_asic_init(sysmem, sh7750_irl(sh4));
    dreamcast_g2_init(sysmem);

    dinfo = drive_get(IF_IDE, 0, 0);
    if (dinfo) {
        gdrom_blk = blk_by_legacy_dinfo(dinfo);
    }
    dreamcast_gdrom_init(sysmem, asic, gdrom_blk);

    pvr = dreamcast_pvr_create(asic);
    dreamcast_maple_init(sysmem, asic, dreamcast_pvr_console(pvr));
    dreamcast_rtc_init(sysmem);

    /*
     * PROM setup runs before any firmware load: a BIOS image is allowed to
     * overwrite the reboot trap at 0xa0000000, as it does under GXemul.
     */
    dreamcast_prom_setup();

    if (machine->firmware) {
        if (load_image_targphys(machine->firmware, 0, DC_BIOS_SIZE, NULL) < 0) {
            error_report("dreamcast: could not load BIOS '%s'",
                         machine->firmware);
            exit(1);
        }
    }

    dc_boot_pc = 0;
    if (machine->kernel_filename) {
        ssize_t size = load_image_targphys(machine->kernel_filename,
                                           DC_RAM_BASE + 0x10000,
                                           DC_RAM_SIZE - 0x10000, NULL);

        if (size < 0) {
            error_report("dreamcast: could not load kernel '%s'",
                         machine->kernel_filename);
            exit(1);
        }
        dc_boot_pc = DC_RAM_BASE + 0x10000;
    } else if (!machine->firmware && gdrom_blk) {
        /* Load the IP.BIN bootstrap from the GD-ROM image. */
        int ret;

        memset(ip_bin, 0, sizeof(ip_bin));
        ret = blk_pread(gdrom_blk, 0, sizeof(ip_bin), ip_bin, 0);
        if (ret < 0) {
            error_report("dreamcast: could not read IP.BIN: %s",
                         strerror(-ret));
        } else {
            dc_mem_write(DC_RAM_BASE + 0x8000, ip_bin, sizeof(ip_bin));
            dc_boot_pc = DC_RAM_BASE + 0x8000;
        }
    }

    qemu_register_reset(dreamcast_cpu_reset, cpu);
}

static void dreamcast_machine_init(MachineClass *mc)
{
    mc->desc = "Sega Dreamcast (SH7750)";
    mc->init = dreamcast_init;
    mc->default_cpu_type = TYPE_SH7750_CPU;
    mc->block_default_type = IF_IDE;
}

DEFINE_MACHINE("dreamcast", dreamcast_machine_init)
