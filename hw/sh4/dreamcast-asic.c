/*
 * Sega Dreamcast system ASIC emulation.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "qemu/osdep.h"
#include "hw/core/irq.h"
#include "hw/sh4/dreamcast.h"
#include "system/memory.h"

#define DC_SYSASIC_BASE 0x005f6900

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

    /*
     * sh_intc_set_irl() maps the presented level to an IRL vector: level 2
     * gives IRL13 (0x3a0), 4 gives IRL11 (0x360), 6 gives IRL9 (0x320), and
     * 0 deasserts all external interrupt lines.
     */
    if (a13) {
        level = 2;
    } else if (a11) {
        level = 4;
    } else if (a9) {
        level = 6;
    } else {
        /* sh_intc_set_irl() uses 0 to deassert every IRL line. */
        level = 0;
    }
    /*
     * The SH4 INTC drops the latched IRL vector when the CPU accepts it, so
     * re-present the current level even when the asserted set did not change.
     */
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

