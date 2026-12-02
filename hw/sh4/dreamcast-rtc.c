/*
 * Sega Dreamcast real-time clock emulation.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "qemu/osdep.h"
#include "hw/sh4/dreamcast.h"
#include "qemu/timer.h"
#include "system/memory.h"

#define DC_RTC_BASE 0x00710000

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

