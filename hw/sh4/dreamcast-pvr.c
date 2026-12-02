/*
 * Sega Dreamcast PowerVR2 emulation.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "qemu/osdep.h"
#include <math.h>
#include "exec/tswap.h"
#include "hw/core/sysbus.h"
#include "hw/sh4/dreamcast.h"
#include "hw/sh4/dreamcast-internal.h"
#include "hw/sh4/dreamcast-pvr.h"
#include "hw/sh4/sh.h"
#include "hw/sh4/sh7750_regs.h"
#include "qemu/main-loop.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "system/address-spaces.h"
#include "system/memory.h"
#include "target/sh4/cpu.h"
#include "ui/console.h"
#include "hw/display/framebuffer.h"

#define DC_VRAM_SIZE  (8 * MiB)
#define DC_PVR_REGS_BASE 0x005f8000
#define DC_PVR_DMA_BASE  0x005f6800
#define DC_PVR_DMA_MORE  0x005f7c00
#define DC_VRAM64_BASE 0x04000000
#define DC_VRAM32_BASE 0x05000000
#define DC_TA_BASE 0x10000000
#define DC_TA_SIZE (8 * MiB)

#define PVRREG_ID 0x00
#define PVRREG_REVISION 0x04
#define PVRREG_RESET 0x08
#define PVRREG_STARTRENDER 0x14
#define PVRREG_PARAM_BASE 0x20
#define PVRREG_VO_BORDER_COL 0x40
#define PVRREG_FB_R_CTRL 0x44
#define PVRREG_FB_R_SOF1 0x50
#define PVRREG_FB_R_SIZE 0x5c
#define PVRREG_TILEBUF_ADDR 0x2c
#define PVRREG_FB_RENDER_CFG 0x48
#define PVRREG_FB_LINESTRIDE 0x4c
#define PVRREG_FB_RENDER_ADDR 0x60
#define PVRREG_BGPLANE_Z 0x88
#define PVRREG_ISP_BACKGND_T 0x8c
#define PVRREG_PAL_CTRL 0x108
#define PVRREG_TSP_CFG 0xe4
#define PVRREG_SPG_VBLANK_INT 0xcc
#define PVRREG_SPG_CONTROL 0xd0
#define PVRREG_SPG_HBLANK 0xd4
#define PVRREG_SPG_LOAD 0xd8
#define PVRREG_SPG_VBLANK 0xdc
#define PVRREG_VO_CONTROL 0xe8
#define PVRREG_VO_STARTX 0xec
#define PVRREG_VO_STARTY 0xf0
#define PVRREG_SYNC_STAT 0x10c
#define PVRREG_TA_OPB_START 0x124
#define PVRREG_TA_OB_START 0x128
#define PVRREG_TA_OPB_CFG 0x140
#define VO_CONTROL_DEFAULT (22 << 16)

#define TA_OPB_CFG_OPAQUEPOLY 0x00000003
#define TA_OPB_CFG_OPAQUEMOD 0x00000030
#define TA_OPB_CFG_TRANSPOLY 0x00000300
#define TA_OPB_CFG_TRANSMOD 0x00003000
#define TA_OPB_CFG_PUNCHTHROUGH 0x00030000

#define PVR_VO_CONTROL_FB_DISABLE 0x00000008
#define PVR_VO_CONTROL_HDOUBLE 0x00000100
#define PVR_FB_R_CTRL_ENABLE 0x00000001

#define PVR_SYNC_VPOS_MASK 0x000003ff
#define PVR_SYNC_FIELD_EVEN 0x00000400
#define PVR_SYNC_BLANK 0x00000800
#define PVR_SYNC_HSYNC 0x00001000
#define PVR_SYNC_VSYNC 0x00002000

/* ------------------------------------------------------------------ */
/* PowerVR2 scanout                                                    */
/* ------------------------------------------------------------------ */

typedef struct DreamcastPvrDmaRequest {
    uint32_t *regs;
    uint32_t src;
    uint32_t dst;
    uint32_t units;
    bool transfer_valid;
} DreamcastPvrDmaRequest;

struct DreamcastPvr {
    SysBusDevice parent_obj;
    MemoryRegion regs;
    MemoryRegion vram;
    MemoryRegion vram_alias;
    MemoryRegion vram_copy64;
    MemoryRegion vram_copy32;
    MemoryRegion tex64;
    MemoryRegion tex32;
    MemoryRegion ta;
    MemoryRegion dma;
    MemoryRegion dma_more;
    MemoryRegionSection fbsection;
    QemuConsole *con;
    QEMUTimer *vblank_timer;
    QEMUTimer *vbout_timer;
    QEMUBH *dma_bh;
    GQueue dma_queue;
    uint64_t frame_start_ns;
    DreamcastAsic *asic;
    struct SH7750State *sh4;
    uint32_t reg[0x2000 / 4];
    uint32_t dma_reg[0x100 / 4];
    uint32_t dma_more_reg[0x100 / 4];
    uint8_t *vram_ptr;
    uint8_t *ta_ram;
    uint8_t *ta_valid;
    uint32_t *ta_cmds;
    size_t ta_ncmds;
    size_t ta_cmdcap;
    int ta_list_type;
    uint32_t *acc;
    float *wbuf;
    int acc_w;
    int acc_h;
    int xsize;
    int ysize;
    int output_width;
    int output_height;
    int start_x;
    int start_y;
    int scale_x;
    int bpp;
    int pixelmode;
    bool invalidate;
};

static void dreamcast_pvr_update_geometry(DreamcastPvr *s)
{
    uint32_t size = s->reg[PVRREG_FB_R_SIZE / 4];
    uint32_t mode = s->reg[PVRREG_FB_R_CTRL / 4];
    int old_x = s->xsize, old_y = s->ysize;
    int old_output_width = s->output_width;
    int old_output_height = s->output_height;
    int old_start_x = s->start_x, old_start_y = s->start_y;
    int old_scale_x = s->scale_x;
    int old_bpp = s->bpp;
    uint32_t vo_control = s->reg[PVRREG_VO_CONTROL / 4];

    s->pixelmode = (mode >> 2) & 3;
    switch (s->pixelmode) {
    case 0:
    case 1: s->bpp = 2; break;
    case 2: s->bpp = 3; break;
    default: s->bpp = 4; break;
    }
    s->xsize = MAX(1, MIN(dreamcast_pvr_fb_width(size), 1024));
    s->ysize = MAX(1, MIN(dreamcast_pvr_fb_height(size), 1024));
    s->output_width = 640;
    s->output_height = 480;
    s->start_x = s->reg[PVRREG_VO_STARTX / 4] & 0x3ff;
    s->start_y = (s->reg[PVRREG_VO_STARTY / 4] & 0x3ff) *
        ((s->reg[PVRREG_SPG_CONTROL / 4] & BIT(4)) ? 2 : 1);
    s->scale_x = (vo_control & PVR_VO_CONTROL_HDOUBLE) ? 2 : 1;

    if (s->xsize != old_x || s->ysize != old_y ||
        s->output_width != old_output_width ||
        s->output_height != old_output_height ||
        s->start_x != old_start_x || s->start_y != old_start_y ||
        s->scale_x != old_scale_x || s->bpp != old_bpp) {
        s->invalidate = true;
        if (s->con) {
            qemu_console_resize(s->con, s->output_width, s->output_height);
        }
    }
}

static uint32_t *dreamcast_pvr_output_row(DreamcastPvr *s, uint8_t *dst)
{
    DisplaySurface *surface = qemu_console_surface(s->con);
    uint8_t *data = surface_data(surface);
    int pitch = surface_stride(surface);
    ptrdiff_t offset = dst - data;
    int y;

    if (offset < 0 || !pitch) {
        return NULL;
    }
    y = offset / pitch;
    if (y + s->start_y >= s->output_height ||
        s->start_x >= s->output_width) {
        return NULL;
    }
    return (uint32_t *)(data + (y + s->start_y) * pitch) + s->start_x;
}

static void dreamcast_pvr_draw_pixel(DreamcastPvr *s, uint32_t *out, int x,
                                     uint32_t color)
{
    int x_offset = x * s->scale_x;
    int width = s->output_width - s->start_x;

    if (x_offset >= width) {
        return;
    }
    out[x_offset] = color;
    if (s->scale_x == 2 && x_offset + 1 < width) {
        out[x_offset + 1] = color;
    }
}

static void dreamcast_pvr_draw555(void *opaque, uint8_t *dst,
                                  const uint8_t *src, int width, int pitch)
{
    DreamcastPvr *s = opaque;
    uint32_t *out = dreamcast_pvr_output_row(s, dst);
    int i;

    if (!out) {
        return;
    }
    for (i = 0; i < width; i++) {
        uint16_t c = lduw_le_p(src + i * 2);
        uint32_t r = (c >> 10) & 0x1f;
        uint32_t g = (c >> 5) & 0x1f;
        uint32_t b = c & 0x1f;

        dreamcast_pvr_draw_pixel(s, out, i,
                                 0xff000000u | ((r << 3) | (r >> 2)) << 16 |
                                 (((g << 3) | (g >> 2)) << 8) |
                                 ((b << 3) | (b >> 2)));
    }
}

static void dreamcast_pvr_draw565(void *opaque, uint8_t *dst,
                                  const uint8_t *src, int width, int pitch)
{
    DreamcastPvr *s = opaque;
    uint32_t *out = dreamcast_pvr_output_row(s, dst);
    int i;

    if (!out) {
        return;
    }
    for (i = 0; i < width; i++) {
        uint16_t c = lduw_le_p(src + i * 2);
        uint32_t r = (c >> 11) & 0x1f;
        uint32_t g = (c >> 5) & 0x3f;
        uint32_t b = c & 0x1f;

        dreamcast_pvr_draw_pixel(s, out, i,
                                 0xff000000u | ((r << 3) | (r >> 2)) << 16 |
                                 (((g << 2) | (g >> 4)) << 8) |
                                 ((b << 3) | (b >> 2)));
    }
}

static void dreamcast_pvr_draw888(void *opaque, uint8_t *dst,
                                  const uint8_t *src, int width, int pitch)
{
    DreamcastPvr *s = opaque;
    uint32_t *out = dreamcast_pvr_output_row(s, dst);
    int i;

    if (!out) {
        return;
    }
    for (i = 0; i < width; i++) {
        uint8_t r = src[i * 3 + 2];
        uint8_t g = src[i * 3 + 1];
        uint8_t b = src[i * 3];

        dreamcast_pvr_draw_pixel(s, out, i,
                                 0xff000000u | (r << 16) | (g << 8) | b);
    }
}

static void dreamcast_pvr_draw0888(void *opaque, uint8_t *dst,
                                   const uint8_t *src, int width, int pitch)
{
    DreamcastPvr *s = opaque;
    uint32_t *out = dreamcast_pvr_output_row(s, dst);
    int i;

    if (!out) {
        return;
    }
    for (i = 0; i < width; i++) {
        uint8_t r = src[i * 4 + 2];
        uint8_t g = src[i * 4 + 1];
        uint8_t b = src[i * 4];

        dreamcast_pvr_draw_pixel(s, out, i,
                                 0xff000000u | (r << 16) | (g << 8) | b);
    }
}

static bool dreamcast_pvr_update(void *opaque)
{
    DreamcastPvr *s = opaque;
    DisplaySurface *surface;
    drawfn draw;
    uint32_t *pixels;
    uint32_t border;
    hwaddr base;
    int stride, first = 0, last = 0;
    int output_stride, x, y;
    bool full_update;

    if (!s->con || s->xsize <= 0 || s->ysize <= 0) {
        return true;
    }
    surface = qemu_console_surface(s->con);
    if (!surface) {
        return true;
    }
    if (!(s->reg[PVRREG_FB_R_CTRL / 4] & PVR_FB_R_CTRL_ENABLE) ||
        (s->reg[PVRREG_VO_CONTROL / 4] & PVR_VO_CONTROL_FB_DISABLE)) {
        if (!s->invalidate) {
            return true;
        }
        border = 0xff000000u |
                 (s->reg[PVRREG_VO_BORDER_COL / 4] & 0x00ffffff);
        pixels = (uint32_t *)surface_data(surface);
        output_stride = surface_stride(surface) / sizeof(*pixels);
        for (y = 0; y < s->output_height; y++) {
            for (x = 0; x < s->output_width; x++) {
                pixels[y * output_stride + x] = border;
            }
        }
        s->invalidate = false;
        qemu_console_update(s->con, 0, 0, s->output_width,
                            s->output_height);
        return true;
    }

    full_update = s->invalidate;
    if (full_update) {
        border = 0xff000000u |
                 (s->reg[PVRREG_VO_BORDER_COL / 4] & 0x00ffffff);
        pixels = (uint32_t *)surface_data(surface);
        output_stride = surface_stride(surface) / sizeof(*pixels);
        for (y = 0; y < s->output_height; y++) {
            for (x = 0; x < s->output_width; x++) {
                pixels[y * output_stride + x] = border;
            }
        }
    }

    base = s->reg[PVRREG_FB_R_SOF1 / 4] & (DC_VRAM_SIZE - 1);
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
                               stride, surface_stride(surface), 0,
                               s->invalidate, draw,
                               s, &first, &last);
    s->invalidate = false;
    if (full_update) {
        qemu_console_update(s->con, 0, 0, s->output_width,
                            s->output_height);
    } else if (first >= 0 && first + s->start_y < s->output_height) {
        int first_output = first + s->start_y;
        int last_output = MIN(last + s->start_y, s->output_height - 1);

        qemu_console_update(s->con, 0, first_output, s->output_width,
                            last_output - first_output + 1);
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

static void dreamcast_pvr_schedule_scanline(DreamcastPvr *s, QEMUTimer *timer,
                                            bool vblank_out);

static void dreamcast_pvr_vblank_in(void *opaque)
{
    DreamcastPvr *s = opaque;

    dreamcast_asic_trigger(s->asic, DC_ASIC_SCANINT1);
    dreamcast_pvr_schedule_scanline(s, s->vblank_timer, false);
}

static void dreamcast_pvr_vblank_out(void *opaque)
{
    DreamcastPvr *s = opaque;

    dreamcast_asic_trigger(s->asic, DC_ASIC_SCANINT2);
    dreamcast_pvr_schedule_scanline(s, s->vbout_timer, true);
}

static uint32_t dreamcast_pvr_sync_stat(DreamcastPvr *s)
{
    DreamcastPvrTiming timing =
        dreamcast_pvr_timing(s->reg[PVRREG_SPG_CONTROL / 4],
                             s->reg[PVRREG_SPG_LOAD / 4]);
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t elapsed = now >= s->frame_start_ns ?
                       now - s->frame_start_ns : 0;
    uint64_t phase = elapsed % timing.frame_period_ns;
    uint64_t phase_ticks;
    uint64_t frame = elapsed / timing.frame_period_ns;
    uint32_t hpos, vpos;
    uint32_t hblank = s->reg[PVRREG_SPG_HBLANK / 4];
    uint32_t vblank = s->reg[PVRREG_SPG_VBLANK / 4];
    uint32_t vo_control = s->reg[PVRREG_VO_CONTROL / 4];
    uint32_t hblank_start = hblank & 0x3ff;
    uint32_t hblank_end = (hblank >> 16) & 0x3ff;
    uint32_t vblank_start = vblank & 0x3ff;
    uint32_t vblank_end = (vblank >> 16) & 0x3ff;
    uint32_t hsync, vsync, blank;
    uint32_t ret = s->reg[PVRREG_SYNC_STAT / 4] & ~0x3fff;

    phase_ticks = phase * timing.pixel_clock / NANOSECONDS_PER_SECOND;
    hpos = phase_ticks % timing.htotal;
    vpos = (phase_ticks / timing.htotal) % timing.vtotal;
    hsync = (hpos >= hblank_start || hpos < hblank_end) ? 0 : 1;
    vsync = (vpos >= vblank_start || vpos < vblank_end) ? 0 : 1;
    blank = (vpos >= vblank_start || vpos < vblank_end ||
             hpos >= hblank_start || hpos < hblank_end) ? 0 : 1;
    if (vo_control & 4) {
        blank ^= 1;
    }
    if (vo_control & 2) {
        vsync ^= 1;
    }
    if (vo_control & 1) {
        hsync ^= 1;
    }

    ret |= vpos & PVR_SYNC_VPOS_MASK;
    ret |= blank ? PVR_SYNC_BLANK : 0;
    ret |= hsync ? PVR_SYNC_HSYNC : 0;
    ret |= vsync ? PVR_SYNC_VSYNC : 0;
    ret |= (frame % 2) ? PVR_SYNC_FIELD_EVEN : 0;
    return ret;
}

static void dreamcast_pvr_schedule_scanline(DreamcastPvr *s, QEMUTimer *timer,
                                            bool vblank_out)
{
    DreamcastPvrTiming timing =
        dreamcast_pvr_timing(s->reg[PVRREG_SPG_CONTROL / 4],
                             s->reg[PVRREG_SPG_LOAD / 4]);
    uint32_t vblank_int = s->reg[PVRREG_SPG_VBLANK_INT / 4];
    uint64_t vblank_line = vblank_out ? (vblank_int >> 16) & 0x3ff :
                                        vblank_int & 0x3ff;
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t elapsed;
    uint64_t frame;
    uint64_t offset;
    uint64_t deadline;

    if (s->reg[PVRREG_SPG_CONTROL / 4] & (1 << 4)) {
        vblank_line <<= 1;
    }
    vblank_line %= timing.vtotal;
    offset = (vblank_line * timing.htotal * NANOSECONDS_PER_SECOND) /
             timing.pixel_clock;
    elapsed = now >= s->frame_start_ns ? now - s->frame_start_ns : 0;
    frame = elapsed / timing.frame_period_ns;
    deadline = s->frame_start_ns + frame * timing.frame_period_ns + offset;
    while (deadline <= now) {
        deadline += timing.frame_period_ns;
    }
    timer_mod(timer, deadline);
}

static void dreamcast_pvr_clear_ta(DreamcastPvr *s)
{
    s->ta_ncmds = 0;
    s->ta_list_type = 0;
    if (s->ta_valid) {
        memset(s->ta_valid, 0, DC_TA_SIZE / 32);
    }
}

static void dreamcast_pvr_ta_command(DreamcastPvr *s, const uint32_t *words)
{
    uint32_t cmd = (words[0] >> 29) & 7;

    if (s->ta_ncmds == s->ta_cmdcap) {
        size_t cap = s->ta_cmdcap ? s->ta_cmdcap * 2 : 256;

        s->ta_cmds = g_realloc(s->ta_cmds, cap * 8 * sizeof(uint32_t));
        s->ta_cmdcap = cap;
    }
    memcpy(s->ta_cmds + s->ta_ncmds * 8, words, 8 * sizeof(uint32_t));
    s->ta_ncmds++;

    if (cmd == 4) {
        s->ta_list_type = (words[0] >> 24) & 7;
    } else if (cmd == 0) {
        uint32_t cfg = s->reg[PVRREG_TA_OPB_CFG / 4];
        unsigned int event = 0;

        switch (s->ta_list_type) {
        case 0:
            if (cfg & TA_OPB_CFG_OPAQUEPOLY) {
                event = DC_ASIC_OPAQUE_DONE;
            }
            break;
        case 1:
            if (cfg & TA_OPB_CFG_OPAQUEMOD) {
                event = DC_ASIC_OPAQUE_MOD_DONE;
            }
            break;
        case 2:
            if (cfg & TA_OPB_CFG_TRANSPOLY) {
                event = DC_ASIC_TRANS_DONE;
            }
            break;
        case 3:
            if (cfg & TA_OPB_CFG_TRANSMOD) {
                event = DC_ASIC_TRANS_MOD_DONE;
            }
            break;
        case 4:
            if (cfg & TA_OPB_CFG_PUNCHTHROUGH) {
                event = DC_ASIC_PVR_PT_DONE;
            }
            break;
        default:
            break;
        }
        if (event) {
            dreamcast_asic_trigger(s->asic, event);
        }
    }
}

static void dreamcast_pvr_ta_store(DreamcastPvr *s, hwaddr addr, uint32_t val)
{
    unsigned int block, word;
    uint32_t words[8];
    int i;

    addr &= DC_TA_SIZE - 1;
    block = addr >> 5;
    word = (addr >> 2) & 7;

    stl_le_p(s->ta_ram + addr, val);
    s->ta_valid[block] |= 1U << word;
    if (s->ta_valid[block] != 0xff) {
        return;
    }

    memcpy(words, s->ta_ram + block * 32, sizeof(words));
    for (i = 0; i < 8; i++) {
        words[i] = le32_to_cpu(words[i]);
    }
    s->ta_valid[block] = 0;
    dreamcast_pvr_ta_command(s, words);
}

static uint64_t dreamcast_ta_read(void *opaque, hwaddr addr, unsigned size)
{
    DreamcastPvr *s = opaque;

    addr &= DC_TA_SIZE - 1;
    return ldl_le_p(s->ta_ram + addr);
}

static void dreamcast_ta_write(void *opaque, hwaddr addr, uint64_t val,
                               unsigned size)
{
    DreamcastPvr *s = opaque;

    addr &= DC_TA_SIZE - 1;
    if (addr & 3) {
        return;
    }
    if (size >= 8) {
        dreamcast_pvr_ta_store(s, addr, val);
        dreamcast_pvr_ta_store(s, addr + 4, val >> 32);
    } else {
        dreamcast_pvr_ta_store(s, addr, val);
    }
}

static const MemoryRegionOps dreamcast_ta_ops = {
    .read = dreamcast_ta_read,
    .write = dreamcast_ta_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 8,
    },
};

/* ------------------------------------------------------------------ */
/* TA command decoding and a small ISP/TSP-like software rasterizer.  */
/*                                                                    */
/* The TA delivers 32-byte packets.  Polygon and sprite headers set up */
/* state; vertices form strips which are rendered into a 32-bit        */
/* accumulation buffer and converted into the PVR frame buffer.       */
/* ------------------------------------------------------------------ */

/* The TA packs variable-length 8/16-word packets into 32-byte blocks.
 * MAME's parameter tables describe how the object-control bits select
 * the length of a polygon or vertex packet. */
static const int pvr_parconfseq[] = {
    1, 2, 3, 2, 3, 4, 5, 6, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 13, 14,
    15, 16, 17, 16, 17, 0, 0, 0, 0, 0, 18, 19, 20, 19, 20, 21, 22, 23,
    22, 23
};
static const int pvr_words_vertex[] = {
    8, 8, 8, 8, 8, 16, 16, 8, 8, 8, 8, 8, 8, 8, 8, 8,
    16, 16, 8, 16, 16, 8, 16, 16
};
static const int pvr_words_polygon[] = {
    8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 16, 16, 8, 8, 8, 8,
    8, 8, 16, 16, 16, 8, 8, 8
};

static unsigned dreamcast_pvr_paramconfig(uint16_t obj)
{
    static int config[128];
    static bool initialized;
    unsigned volume, coltype, texture, offset, uv16, idx, p = 0;
    unsigned a, b, d, e;

    if (!initialized) {
        for (a = 0; a <= 1; a++) {
            for (b = 0; b <= 3; b++) {
                for (d = 0; d <= 1; d++) {
                    for (e = 0; e <= 1; e++) {
                        idx = (a << 6) | (b << 4) | (d << 2) | e;
                        config[idx] = pvr_parconfseq[p];
                    }
                }
                p++;
                for (d = 0; d <= 1; d++) {
                    for (e = 0; e <= 1; e++) {
                        idx = (a << 6) | (b << 4) | (1 << 3) |
                              (d << 2) | e;
                        config[idx] = pvr_parconfseq[p++];
                    }
                }
            }
        }
        initialized = true;
    }

    volume = (obj >> 6) & 1;
    coltype = (obj >> 4) & 3;
    texture = (obj >> 3) & 1;
    offset = (obj >> 2) & 1;
    uv16 = obj & 1;
    idx = (volume << 6) | (coltype << 4) | (texture << 3) |
          (offset << 2) | uv16;
    return config[idx];
}

static unsigned dreamcast_pvr_packet_words(const uint32_t *w, int global_type,
                                           int list,
                                           unsigned vertex_config)
{
    unsigned type = (w[0] >> 29) & 7;
    /* MAME looks up the packet configuration with objcontrol & 0x3d: the
     * gouraud and volume bits do not select the packet layout. */
    uint16_t obj = w[0] & 0x3d;
    unsigned config;

    if (type != 4 && type != 5 && type != 7) {
        return 8;
    }
    config = dreamcast_pvr_paramconfig(obj);
    if (type == 7) {
        return dreamcast_pvr_vertex_packet_words(
            global_type, list, pvr_words_vertex[vertex_config]);
    }
    if (type == 4) {
        unsigned int header_list = (w[0] >> 24) & 7;

        return dreamcast_pvr_polygon_header_words(
            header_list, pvr_words_polygon[config]);
    }
    return 8;
}

typedef struct PvrVert {
    float x, y, w;
    float u, v;
    uint32_t base;
    uint32_t off;
} PvrVert;

typedef struct PvrTex {
    int list;
    unsigned blend;
    unsigned sizex, sizey;
    unsigned bits;
    unsigned address;
    unsigned codebase;
    unsigned pixel_format;
    unsigned tsinst;
    unsigned filter;
    unsigned palette;
    unsigned u_mode, v_mode;
    bool strideselect;
    bool textured;
    bool twiddled;
    bool vq;
    bool ignore_alpha;
} PvrTex;

typedef struct PvrStrip {
    PvrTex tex;
    size_t first;
    size_t count;
} PvrStrip;

typedef struct PvrScene {
    PvrVert *verts;
    size_t nverts, capverts;
    PvrStrip *strips;
    size_t nstrips, capstrips;
    PvrTex cur;
    size_t open;
    bool has_open;
    unsigned color_fmt;
    unsigned header_type;
    uint32_t poly_base;
    uint32_t poly_off;
    uint32_t last_poly_base;
    bool force_alpha;
    bool offset_enable;
    bool uv16;
    bool vertex16;
    unsigned packet_config;
} PvrScene;

static float dreamcast_pvr_f32(uint32_t v)
{
    float f;

    memcpy(&f, &v, sizeof(f));
    return f;
}

static uint32_t dreamcast_pvr_pack(float a, float r, float g, float b)
{
    return ((uint32_t)dreamcast_pvr_float_color(a) << 24) |
           ((uint32_t)dreamcast_pvr_float_color(r) << 16) |
           ((uint32_t)dreamcast_pvr_float_color(g) << 8) |
           dreamcast_pvr_float_color(b);
}

static void dreamcast_pvr_scene_close(PvrScene *sc)
{
    if (sc->has_open) {
        sc->strips[sc->open].count = sc->nverts - sc->strips[sc->open].first;
        sc->has_open = false;
    }
}

static void dreamcast_pvr_scene_add(PvrScene *sc, const PvrVert *v)
{
    PvrStrip *strip;

    if (sc->nverts == sc->capverts) {
        size_t cap = sc->capverts ? sc->capverts * 2 : 256;

        sc->verts = g_realloc(sc->verts, cap * sizeof(*sc->verts));
        sc->capverts = cap;
    }
    if (!sc->has_open) {
        if (sc->nstrips == sc->capstrips) {
            size_t cap = sc->capstrips ? sc->capstrips * 2 : 64;

            sc->strips = g_realloc(sc->strips, cap * sizeof(*sc->strips));
            sc->capstrips = cap;
        }
        strip = &sc->strips[sc->nstrips++];
        strip->tex = sc->cur;
        strip->first = sc->nverts;
        strip->count = 0;
        sc->open = sc->nstrips - 1;
        sc->has_open = true;
    }
    sc->verts[sc->nverts++] = *v;
}

static uint32_t dreamcast_pvr_intensity(uint32_t c, float intensity)
{
    return ((uint32_t)dreamcast_pvr_scale_color(c >> 24, intensity) << 24) |
           ((uint32_t)dreamcast_pvr_scale_color(c >> 16, intensity) << 16) |
           ((uint32_t)dreamcast_pvr_scale_color(c >> 8, intensity) << 8) |
           dreamcast_pvr_scale_color(c, intensity);
}

static void dreamcast_pvr_scene_header(PvrScene *sc, const uint32_t *w)
{
    uint32_t cmd = w[0];
    uint32_t mode2 = w[2];
    uint32_t mode3 = w[3];
    unsigned type = (cmd >> 29) & 7;
    unsigned usize = (mode2 >> 3) & 7;
    unsigned vsize = mode2 & 7;
    unsigned mipmap_offset = 0;
    bool paletted;
    bool mipmapped;
    dreamcast_pvr_scene_close(sc);

    sc->header_type = type;
    sc->cur.list = (cmd >> 24) & 7;
    sc->packet_config = dreamcast_pvr_paramconfig(cmd & 0x3d);
    sc->cur.blend = (mode2 >> 26) & 0x3f;
    sc->cur.tsinst = (mode2 >> 6) & 3;
    sc->cur.filter = (mode2 >> 13) & 3;
    sc->cur.textured = !!(cmd & 8);
    sc->offset_enable = sc->cur.textured && !!(cmd & 4);
    paletted = ((mode3 >> 27) & 7) == 5 || ((mode3 >> 27) & 7) == 6;
    mipmapped = !!(mode3 & BIT(31)) &&
                (paletted || !(mode3 & BIT(26)));
    if (mipmapped) {
        vsize = usize;
    }
    sc->cur.ignore_alpha = !!(mode2 & BIT(19));
    sc->cur.u_mode = (mode2 & BIT(16)) ? 2 : ((mode2 & BIT(18)) ? 1 : 0);
    sc->cur.v_mode = (mode2 & BIT(15)) ? 2 : ((mode2 & BIT(17)) ? 1 : 0);
    sc->cur.sizex = 1U << (3 + usize);
    sc->cur.sizey = 1U << (3 + vsize);
    sc->cur.bits = 3 + MIN(usize, vsize);
    sc->cur.address = (mode3 & 0x1fffff) << 3;
    sc->cur.codebase = sc->cur.address;
    sc->cur.pixel_format = (mode3 >> 27) & 7;
    sc->cur.twiddled = !(mode3 & BIT(26));
    sc->cur.vq = !!(mode3 & BIT(30));
    sc->cur.strideselect = !!(mode3 & BIT(25));
    sc->cur.palette = (mode3 >> 21) & 0x3f;
    if (sc->cur.vq) {
        sc->cur.address += 0x800;
    }
    if (mipmapped) {
        mipmap_offset = dreamcast_pvr_mipmap_offset(sc->cur.pixel_format,
                                                    sc->cur.vq, usize);
        sc->cur.address += mipmap_offset;
    }

    sc->color_fmt = (cmd >> 4) & 3;
    sc->force_alpha = !(mode2 & BIT(20));
    sc->uv16 = !!(cmd & 1);
    sc->vertex16 = false;

    if (type == 5) {
        sc->poly_base = w[4];
        sc->poly_off = sc->offset_enable ? w[5] : 0;
    } else {
        switch (sc->color_fmt) {
        case 2: {
            const uint32_t *c = sc->offset_enable ? w + 8 : w + 4;

            sc->poly_base = dreamcast_pvr_pack(dreamcast_pvr_f32(c[0]),
                                               dreamcast_pvr_f32(c[1]),
                                               dreamcast_pvr_f32(c[2]),
                                               dreamcast_pvr_f32(c[3]));
            sc->poly_off = 0;
            if (sc->offset_enable) {
                sc->poly_off = dreamcast_pvr_pack(dreamcast_pvr_f32(w[12]),
                                                  dreamcast_pvr_f32(w[13]),
                                                  dreamcast_pvr_f32(w[14]),
                                                  dreamcast_pvr_f32(w[15]));
            }
            sc->last_poly_base = sc->poly_base;
            break;
        }
        case 3:
            sc->poly_base = sc->last_poly_base;
            sc->poly_off = 0;
            break;
        default:
            sc->poly_base = 0;
            sc->poly_off = 0;
            break;
        }
    }
    if (sc->force_alpha && type == 5) {
        sc->poly_base |= 0xff000000u;
        if (sc->offset_enable) {
            sc->poly_off |= 0xff000000u;
        }
    } else if (sc->force_alpha &&
               (sc->color_fmt == 2 || sc->color_fmt == 3)) {
        sc->poly_base |= 0xff000000u;
        if (sc->offset_enable) {
            sc->poly_off |= 0xff000000u;
        }
    }
}

static void dreamcast_pvr_scene_vertex(PvrScene *sc, const uint32_t *w,
                                       unsigned nwords)
{
    PvrVert v;
    bool have16 = nwords == 16;

    memset(&v, 0, sizeof(v));
    v.x = dreamcast_pvr_f32(w[1]);
    v.y = dreamcast_pvr_f32(w[2]);
    v.w = dreamcast_pvr_f32(w[3]);
    sc->vertex16 = have16;

    if (sc->cur.textured) {
        if (sc->uv16) {
            v.u = dreamcast_pvr_uv16(w[4] >> 16);
            v.v = dreamcast_pvr_uv16(w[4] & 0xffff);
        } else {
            v.u = dreamcast_pvr_f32(w[4]);
            v.v = dreamcast_pvr_f32(w[5]);
        }
    }

    switch (sc->color_fmt) {
    case 0:
        v.base = w[6];
        v.off = 0;
        break;
    case 1: {
        const uint32_t *c = have16 ? w + 8 : w + 4;

        v.base = dreamcast_pvr_pack(dreamcast_pvr_f32(c[0]),
                                    dreamcast_pvr_f32(c[1]),
                                    dreamcast_pvr_f32(c[2]),
                                    dreamcast_pvr_f32(c[3]));
        v.off = have16 ?
                dreamcast_pvr_pack(dreamcast_pvr_f32(w[12]),
                                   dreamcast_pvr_f32(w[13]),
                                   dreamcast_pvr_f32(w[14]),
                                   dreamcast_pvr_f32(w[15])) : 0;
        break;
    }
    case 2:
    case 3: {
        float intensity = dreamcast_pvr_f32(w[6]);
        float oi = sc->offset_enable ? dreamcast_pvr_f32(w[7]) : 0.0f;

        v.base = dreamcast_pvr_intensity(sc->poly_base, intensity);
        v.off = sc->offset_enable ?
                dreamcast_pvr_intensity(sc->poly_off, oi) : 0;
        break;
    }
    default:
        v.base = 0xffffffffu;
        v.off = 0;
        break;
    }
    dreamcast_pvr_scene_add(sc, &v);
}

static void dreamcast_pvr_scene_sprite(PvrScene *sc, const uint32_t *w)
{
    static const unsigned xyidx[4][3] = {
        { 1, 2, 3 }, { 4, 5, 6 }, { 10, 11, 12 }, { 7, 8, 9 }
    };
    static const unsigned uvword[4] = { 13, 14, 15, 15 };
    PvrVert v[4];
    int i;

    memset(v, 0, sizeof(v));
    for (i = 0; i < 4; i++) {
        v[i].x = dreamcast_pvr_f32(w[xyidx[i][0]]);
        v[i].y = dreamcast_pvr_f32(w[xyidx[i][1]]);
        v[i].w = dreamcast_pvr_f32(w[xyidx[i][2]]);
        v[i].base = sc->poly_base;
        v[i].off = sc->poly_off;
    }
    v[2].w = v[0].w + v[3].w - v[1].w;
    if (sc->cur.textured) {
        v[0].u = dreamcast_pvr_uv16(w[uvword[0]] >> 16);
        v[0].v = dreamcast_pvr_uv16(w[uvword[0]] & 0xffff);
        v[1].u = dreamcast_pvr_uv16(w[uvword[1]] >> 16);
        v[1].v = dreamcast_pvr_uv16(w[uvword[1]] & 0xffff);
        v[3].u = dreamcast_pvr_uv16(w[uvword[2]] >> 16);
        v[3].v = dreamcast_pvr_uv16(w[uvword[2]] & 0xffff);
        v[2].u = v[0].u + v[3].u - v[1].u;
        v[2].v = v[0].v + v[3].v - v[1].v;
    }
    for (i = 0; i < 4; i++) {
        dreamcast_pvr_scene_add(sc, &v[i]);
    }
    dreamcast_pvr_scene_close(sc);
}

static unsigned dreamcast_pvr_uv(float uv, unsigned size, unsigned mode)
{
    int v = (int)floorf(uv);
    unsigned mask = size - 1;

    switch (mode) {
    case 1:
        return ((v & size) ? ~v : v) & mask;
    case 2:
        return (unsigned)MAX(0, MIN((int)size - 1, v));
    default:
        return (unsigned)v & mask;
    }
}

static uint32_t dreamcast_pvr_palette_entry(DreamcastPvr *s, unsigned index)
{
    unsigned fmt = s->reg[PVRREG_PAL_CTRL / 4] & 3;
    return dreamcast_pvr_palette_color(s->reg[0x1000 / 4 + index], fmt);
}

static uint32_t dreamcast_pvr_texel(DreamcastPvr *s, const PvrTex *tex,
                                    float uf, float vf)
{
    const unsigned mask = DC_VRAM_SIZE - 1;
    unsigned u, v, addr, index = 0;
    uint8_t *ram = s->vram_ptr;
    uint16_t c16 = 0;
    uint32_t c;
    bool paletted = tex->pixel_format == 5 || tex->pixel_format == 6;

    if (!tex->textured) {
        return 0xffffffffu;
    }
    u = dreamcast_pvr_uv(uf, tex->sizex, tex->u_mode);
    v = dreamcast_pvr_uv(vf, tex->sizey, tex->v_mode);

    if (tex->pixel_format == 3 && !tex->vq) {
        uint16_t yuv0, yuv1;

        if (tex->twiddled) {
            unsigned off = dreamcast_pvr_dilate(u & ~1U, tex->bits, true) +
                           dreamcast_pvr_dilate(v, tex->bits, false);

            addr = tex->address + off * 2;
            yuv0 = lduw_le_p(ram + (addr & mask));
            yuv1 = lduw_le_p(ram + ((addr + 4) & mask));
        } else {
            unsigned stride = tex->sizex;
            uint32_t tcfg = s->reg[PVRREG_TSP_CFG / 4];

            if (tex->strideselect) {
                stride = (tcfg & 0x1f) * 32;
            }
            addr = tex->address + (v * stride + (u & ~1U)) * 2;
            yuv0 = lduw_le_p(ram + (addr & mask));
            yuv1 = lduw_le_p(ram + ((addr + 2) & mask));
        }
        return dreamcast_pvr_yuv422(yuv0, yuv1, u);
    }

    if (tex->vq) {
        unsigned halfbits = tex->bits ? tex->bits - 1 : 0;
        unsigned idx = tex->address +
                       dreamcast_pvr_dilate(u >> 1, halfbits, true) +
                       dreamcast_pvr_dilate(v >> 1, halfbits, false);
        unsigned entry = tex->codebase + 8 * ram[idx & mask];

        if (paletted) {
            entry += dreamcast_pvr_dilate(u & 1, tex->bits, true) +
                     dreamcast_pvr_dilate(v & 3, 2, false);
            index = ram[entry & mask];
            if (tex->pixel_format == 5) {
                index &= 0xf;
            }
        } else {
            entry += (dreamcast_pvr_dilate(u & 1, tex->bits, true) +
                      dreamcast_pvr_dilate(v & 1, tex->bits, false)) * 2;
            c16 = lduw_le_p(ram + (entry & mask));
        }
    } else if (tex->twiddled || paletted) {
        unsigned off = dreamcast_pvr_dilate(u, tex->bits, true) +
                       dreamcast_pvr_dilate(v, tex->bits, false);

        if (tex->pixel_format == 5) {
            index = (ram[(tex->address + (off >> 1)) & mask] >>
                     ((off & 1) * 4)) & 0xf;
        } else if (tex->pixel_format == 6) {
            index = ram[(tex->address + off) & mask];
        } else {
            addr = tex->address + off * 2;
            c16 = lduw_le_p(ram + (addr & mask));
        }
    } else {
        unsigned stride = tex->sizex;
        uint32_t tcfg = s->reg[PVRREG_TSP_CFG / 4];

        if (tex->strideselect) {
            stride = (tcfg & 0x1f) * 32;
        }
        addr = tex->address + (v * stride + u) * 2;
        c16 = lduw_le_p(ram + (addr & mask));
    }

    switch (tex->pixel_format) {
    case 0:
    case 1:
    case 2:
        c = dreamcast_pvr_texel_color(c16, tex->pixel_format,
                                      !tex->twiddled && !tex->vq);
        break;
    case 5:
        c = dreamcast_pvr_palette_entry(s, (tex->palette & 0x3f) * 16 +
                                        index);
        break;
    case 6:
        c = dreamcast_pvr_palette_entry(s, (tex->palette & 0x30) * 16 +
                                        index);
        break;
    default:
        c = c16 | 0xff000000u;
        break;
    }
    return c;
}

static uint32_t dreamcast_pvr_blend(uint32_t s, uint32_t d, unsigned mode)
{
    uint32_t src;
    uint32_t dst;

    switch (mode >> 3) {
    case 0: src = 0; break;
    case 1: src = s; break;
    case 2:
        src = dreamcast_pvr_blend_color(s, d);
        break;
    case 3:
        src = dreamcast_pvr_blend_inverse_color(s, d);
        break;
    case 4:
        src = dreamcast_pvr_blend_alpha(s, s);
        break;
    case 5:
        src = dreamcast_pvr_blend_inverse_alpha(s, s);
        break;
    case 6:
        src = dreamcast_pvr_blend_alpha(s, d);
        break;
    default:
        src = dreamcast_pvr_blend_inverse_alpha(s, d);
        break;
    }

    switch (mode & 7) {
    case 0: dst = 0; break;
    case 1: dst = d; break;
    case 2:
        dst = dreamcast_pvr_blend_color(d, s);
        break;
    case 3:
        dst = dreamcast_pvr_blend_inverse_color(d, s);
        break;
    case 4:
        dst = dreamcast_pvr_blend_alpha(d, s);
        break;
    case 5:
        dst = dreamcast_pvr_blend_inverse_alpha(d, s);
        break;
    case 6:
        dst = dreamcast_pvr_blend_alpha(d, d);
        break;
    default:
        dst = dreamcast_pvr_blend_inverse_alpha(d, d);
        break;
    }
    return dreamcast_pvr_blend_add(src, dst);
}

static uint32_t dreamcast_pvr_sample(DreamcastPvr *s, const PvrTex *tex,
                                     float u, float v, uint32_t base,
                                     uint32_t off)
{
    uint32_t c;

    if (!tex->textured) {
        return dreamcast_pvr_blend_add_rgb(base, off) |
               (base & 0xff000000u);
    }

    c = dreamcast_pvr_texel(s, tex, u, v);
    off &= 0x00ffffff;

    switch (tex->tsinst) {
    case 0:
        c = dreamcast_pvr_blend_add_rgb(c, off) | (c & 0xff000000u);
        break;
    case 1:
        c = dreamcast_pvr_blend_add_rgb(
                dreamcast_pvr_blend_color(c, base), off) |
            (c & 0xff000000u);
        break;
    case 2:
        c = dreamcast_pvr_blend_add_rgb(
                dreamcast_pvr_blend_add_rgb(
                    dreamcast_pvr_blend_alpha(c, c),
                    dreamcast_pvr_blend_inverse_alpha(base, c)), off) |
            (base & 0xff000000u);
        break;
    case 3:
        c = dreamcast_pvr_blend_add_rgb(
                dreamcast_pvr_blend_color(c, base), off) |
            ((uint32_t)(((c >> 24) * (base >> 24)) >> 8) << 24);
        break;
    default:
        break;
    }
    return c;
}

typedef struct PvrAttrs {
    float u, v, w;
    float r, g, b, a;
    float or, og, ob;
} PvrAttrs;

static PvrAttrs dreamcast_pvr_attrs(const PvrTex *tex, const PvrVert *v)
{
    PvrAttrs a;

    /* The TA interpolates u*w and v*w linearly, then divides by w.
       UVs are normalized: 1.0 spans one whole texture. */
    a.u = (v->w ? v->u * v->w : v->u) * tex->sizex;
    a.v = (v->w ? v->v * v->w : v->v) * tex->sizey;
    a.w = v->w;
    a.r = ((v->base >> 16) & 0xff) / 256.0f;
    a.g = ((v->base >> 8) & 0xff) / 256.0f;
    a.b = (v->base & 0xff) / 256.0f;
    a.a = (v->base >> 24) / 256.0f;
    a.or = ((v->off >> 16) & 0xff) / 256.0f;
    a.og = ((v->off >> 8) & 0xff) / 256.0f;
    a.ob = (v->off & 0xff) / 256.0f;
    return a;
}

static void dreamcast_pvr_triangle(DreamcastPvr *s, const PvrStrip *strip,
                                   const PvrVert *v0, const PvrVert *v1,
                                   const PvrVert *v2)
{
    PvrAttrs a0 = dreamcast_pvr_attrs(&strip->tex, v0);
    PvrAttrs a1 = dreamcast_pvr_attrs(&strip->tex, v1);
    PvrAttrs a2 = dreamcast_pvr_attrs(&strip->tex, v2);
    float area = (v1->x - v0->x) * (v2->y - v0->y) -
                 (v1->y - v0->y) * (v2->x - v0->x);
    float inv;
    int x0, x1, y0, y1;
    int x, y;

    if (fabsf(area) < 0.0001f) {
        return;
    }
    inv = 1.0f / area;
    x0 = MAX(0, (int)floorf(MIN(MIN(v0->x, v1->x), v2->x)));
    y0 = MAX(0, (int)floorf(MIN(MIN(v0->y, v1->y), v2->y)));
    x1 = MIN(s->acc_w - 1, (int)ceilf(MAX(MAX(v0->x, v1->x), v2->x)));
    y1 = MIN(s->acc_h - 1, (int)ceilf(MAX(MAX(v0->y, v1->y), v2->y)));

    for (y = y0; y <= y1; y++) {
        for (x = x0; x <= x1; x++) {
            float px = x + 0.5f;
            float py = y + 0.5f;
            float e0 = (v1->x - v0->x) * (py - v0->y) -
                       (v1->y - v0->y) * (px - v0->x);
            float e1 = (v2->x - v1->x) * (py - v1->y) -
                       (v2->y - v1->y) * (px - v1->x);
            float e2 = (v0->x - v2->x) * (py - v2->y) -
                       (v0->y - v2->y) * (px - v2->x);
            float b0, b1, b2;
            PvrAttrs a;
            uint32_t base, off, c;
            size_t ofs;

            if (area > 0) {
                if (e0 < 0 || e1 < 0 || e2 < 0) {
                    continue;
                }
            } else {
                if (e0 > 0 || e1 > 0 || e2 > 0) {
                    continue;
                }
            }
            b0 = e1 * inv;
            b1 = e2 * inv;
            b2 = e0 * inv;

            a.u = b0 * a0.u + b1 * a1.u + b2 * a2.u;
            a.v = b0 * a0.v + b1 * a1.v + b2 * a2.v;
            a.w = b0 * a0.w + b1 * a1.w + b2 * a2.w;
            a.r = b0 * a0.r + b1 * a1.r + b2 * a2.r;
            a.g = b0 * a0.g + b1 * a1.g + b2 * a2.g;
            a.b = b0 * a0.b + b1 * a1.b + b2 * a2.b;
            a.a = b0 * a0.a + b1 * a1.a + b2 * a2.a;
            a.or = b0 * a0.or + b1 * a1.or + b2 * a2.or;
            a.og = b0 * a0.og + b1 * a1.og + b2 * a2.og;
            a.ob = b0 * a0.ob + b1 * a1.ob + b2 * a2.ob;

            ofs = y * s->acc_w + x;
            base = dreamcast_pvr_pack(a.a, a.r, a.g, a.b);
            off = dreamcast_pvr_pack(0.0f, a.or, a.og, a.ob);
            if (!dreamcast_pvr_wbuffer_pass(a.w, s->wbuf[ofs])) {
                continue;
            }
            c = dreamcast_pvr_sample(s, &strip->tex,
                                     a.w ? a.u / a.w : a.u,
                                     a.w ? a.v / a.w : a.v, base, off);
            if (strip->tex.list == 0) {
                s->acc[ofs] = c;
                s->wbuf[ofs] = a.w;
            } else if (c & 0xff000000u) {
                s->acc[ofs] = strip->tex.ignore_alpha ? c :
                    dreamcast_pvr_blend(c, s->acc[ofs], strip->tex.blend);
                s->wbuf[ofs] = a.w;
            }
        }
    }
}

static void dreamcast_pvr_ensure_acc(DreamcastPvr *s)
{
    size_t n = (size_t)s->xsize * s->ysize;

    if (s->acc_w == s->xsize && s->acc_h == s->ysize && s->acc &&
        s->wbuf) {
        return;
    }
    g_free(s->acc);
    g_free(s->wbuf);
    s->acc_w = s->xsize;
    s->acc_h = s->ysize;
    s->acc = g_malloc0(n * sizeof(*s->acc));
    s->wbuf = g_malloc0(n * sizeof(*s->wbuf));
}

static void dreamcast_pvr_store_vram(DreamcastPvr *s, hwaddr addr,
                                     const uint8_t *pixel, unsigned int size)
{
    unsigned int i;

    for (i = 0; i < size; i++) {
        s->vram_ptr[(addr + i) & (DC_VRAM_SIZE - 1)] = pixel[i];
    }
}

static void dreamcast_pvr_write_fb(DreamcastPvr *s)
{
    unsigned packmode = s->reg[PVRREG_FB_RENDER_CFG / 4] & 7;
    hwaddr base = s->reg[PVRREG_FB_RENDER_ADDR / 4] & (DC_VRAM_SIZE - 1);
    unsigned depth = (s->reg[PVRREG_FB_R_CTRL / 4] >> 2) & 3;
    unsigned render_bpp = dreamcast_pvr_render_bpp(depth);
    /* FB_LINESTRIDE counts 8-byte units. */
    unsigned stride = (s->reg[PVRREG_FB_LINESTRIDE / 4] & 0x7ff) << 3;
    int x, y;

    if (!stride) {
        stride = s->xsize * render_bpp;
    }
    for (y = 0; y < s->acc_h; y++) {
        hwaddr row = base + y * stride;

        for (x = 0; x < s->acc_w; x++) {
            uint32_t c = s->acc[y * s->acc_w + x];
            hwaddr addr = row + x * render_bpp;
            uint8_t pixel[4];
            uint32_t packed = dreamcast_pvr_framebuffer_pixel(c, packmode,
                                                               depth);

            stl_le_p(pixel, packed);
            dreamcast_pvr_store_vram(s, addr, pixel, render_bpp);
        }
    }
    s->invalidate = true;
}

static void dreamcast_pvr_render(DreamcastPvr *s)
{
    static const int list_order[] = { 0, 2, 4 };
    PvrScene sc;
    size_t i, j, k;
    unsigned l;
    hwaddr background_addr;
    uint32_t background;

    memset(&sc, 0, sizeof(sc));
    for (i = 0; i < s->ta_ncmds; i++) {
        const uint32_t *block = s->ta_cmds + i * 8;
        uint32_t words[16];
        unsigned type = (block[0] >> 29) & 7;
        unsigned nwords;

        if (type != 0 && type != 1 && type != 2 && type != 4 &&
            type != 5 && type != 7) {
            continue;
        }
        nwords = dreamcast_pvr_packet_words(block, sc.header_type,
                                            sc.cur.list, sc.packet_config);
        if (nwords == 16) {
            if (i + 1 >= s->ta_ncmds) {
                break;
            }
            memcpy(words, block, 8 * sizeof(uint32_t));
            memcpy(words + 8, s->ta_cmds + (i + 1) * 8,
                   8 * sizeof(uint32_t));
            i++;
        } else {
            memcpy(words, block, 8 * sizeof(uint32_t));
        }

        switch (type) {
        case 0:
            dreamcast_pvr_scene_close(&sc);
            break;
        case 4:
        case 5:
            sc.header_type = type;
            sc.cur.list = (words[0] >> 24) & 7;
            dreamcast_pvr_scene_header(&sc, words);
            break;
        case 7:
            if (sc.header_type == 5) {
                dreamcast_pvr_scene_sprite(&sc, words);
            } else {
                dreamcast_pvr_scene_vertex(&sc, words, nwords);
                if (words[0] & BIT(28)) {
                    dreamcast_pvr_scene_close(&sc);
                }
            }
            break;
        default:
            break;
        }
    }
    dreamcast_pvr_scene_close(&sc);

    dreamcast_pvr_ensure_acc(s);
    background_addr = dreamcast_pvr_background_offset(
        s->reg[PVRREG_PARAM_BASE / 4],
        s->reg[PVRREG_ISP_BACKGND_T / 4]);
    background = ldl_le_p(s->vram_ptr +
                          (background_addr & (DC_VRAM_SIZE - 1)));
    for (i = 0; i < (size_t)s->acc_w * s->acc_h; i++) {
        s->acc[i] = background;
        s->wbuf[i] = 0.0f;
    }

    for (l = 0; l < ARRAY_SIZE(list_order); l++) {
        for (j = 0; j < sc.nstrips; j++) {
            PvrStrip *strip = &sc.strips[j];

            if (strip->tex.list != list_order[l]) {
                continue;
            }
            for (k = strip->first;
                 k + 2 < strip->first + strip->count; k++) {
                dreamcast_pvr_triangle(s, strip, &sc.verts[k],
                                       &sc.verts[k + 1],
                                       &sc.verts[k + 2]);
            }
        }
    }

    dreamcast_pvr_write_fb(s);
    dreamcast_pvr_invalidate(s);
    /* Only a finished frame needs a refresh, not every vblank. */
    if (s->con) {
        qemu_console_hw_invalidate(s->con);
    }

    g_free(sc.verts);
    g_free(sc.strips);
    dreamcast_pvr_clear_ta(s);
}

static uint64_t dreamcast_pvr_read(void *opaque, hwaddr addr, unsigned size)
{
    DreamcastPvr *s = opaque;
    hwaddr reg_addr = addr & ~(hwaddr)3;
    uint32_t value;

    switch (reg_addr) {
    case PVRREG_ID:
        value = 0x17fd11db;
        break;
    case PVRREG_REVISION:
        value = 0x00000011;
        break;
    case PVRREG_SYNC_STAT:
        value = dreamcast_pvr_sync_stat(s);
        break;
    default:
        value = s->reg[reg_addr / 4];
        break;
    }
    return dreamcast_pvr_mmio_read(value, addr & 3, size,
                                   target_big_endian());
}

static void dreamcast_pvr_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    DreamcastPvr *s = opaque;
    hwaddr reg_addr = addr & ~(hwaddr)3;
    uint32_t *reg = &s->reg[reg_addr / 4];
    uint32_t value = dreamcast_pvr_mmio_merge(*reg, val, addr & 3, size,
                                               target_big_endian());

    switch (reg_addr) {
    case PVRREG_RESET:
        *reg = value;
        if (value & 3) {
            dreamcast_pvr_clear_ta(s);
        }
        return;
    case PVRREG_STARTRENDER:
        dreamcast_pvr_render(s);
        dreamcast_asic_trigger(s->asic, DC_ASIC_RENDER_DONE);
        return;
    default:
        *reg = value;
        if (reg_addr == PVRREG_FB_R_CTRL ||
            reg_addr == PVRREG_FB_R_SIZE) {
            dreamcast_pvr_update_geometry(s);
            s->invalidate = true;
        } else if (reg_addr == PVRREG_FB_R_SOF1 ||
                   reg_addr == PVRREG_VO_BORDER_COL) {
            s->invalidate = true;
        } else if (reg_addr == PVRREG_VO_CONTROL) {
            dreamcast_pvr_update_geometry(s);
            s->invalidate = true;
        } else if (reg_addr == PVRREG_VO_STARTX ||
                   reg_addr == PVRREG_VO_STARTY) {
            dreamcast_pvr_update_geometry(s);
            s->invalidate = true;
        }
        if (reg_addr == PVRREG_SPG_CONTROL ||
            reg_addr == PVRREG_SPG_LOAD) {
            if (reg_addr == PVRREG_SPG_CONTROL) {
                dreamcast_pvr_update_geometry(s);
            }
            s->frame_start_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
            dreamcast_pvr_schedule_scanline(s, s->vblank_timer, false);
            dreamcast_pvr_schedule_scanline(s, s->vbout_timer, true);
        } else if (reg_addr == PVRREG_SPG_VBLANK_INT) {
            dreamcast_pvr_schedule_scanline(s, s->vblank_timer, false);
            dreamcast_pvr_schedule_scanline(s, s->vbout_timer, true);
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
    uint32_t value = s->dma_reg[(addr / 4) & 0x3f];

    return dreamcast_pvr_mmio_read(value, addr & 3, size,
                                   target_big_endian());
}

/*
 * The Sega BIOS keeps its TA upload queue in RAM and uses the low two bits of
 * each descriptor's flags field as a state machine: 1 is queued, 2 is in
 * flight, and 0 is done.  A completed PVR DMA must move every in-flight
 * descriptor to done or the BIOS wait loop never observes completion.
 *
 * This is the BIOS-owned queue at 0x8c204e28 (two groups of eight 32-byte
 * descriptors, 256 bytes apart), addressed through its physical alias.
 */
static void dreamcast_pvr_finish_ta_descriptors(DreamcastPvr *s)
{
    const hwaddr base = 0x0c204e28;
    uint8_t buf[4];
    uint32_t flags;
    int group, index;

    for (group = 0; group < 2; group++) {
        for (index = 0; index < 8; index++) {
            hwaddr addr = base + group * 0x100 + index * 0x20 + 0x18;

            dc_mem_read(addr, buf, sizeof(buf));
            flags = ldl_le_p(buf);
            if ((flags & 3) == 2) {
                stl_le_p(buf, flags & ~3U);
                dc_mem_write(addr, buf, sizeof(buf));
            }
        }
    }
}

static void dreamcast_pvr_dma_bh(void *opaque)
{
    DreamcastPvr *s = opaque;
    DreamcastPvrDmaRequest *request;

    while ((request = g_queue_pop_head(&s->dma_queue))) {
        uint32_t units = request->units;
        uint32_t i, j;
        uint8_t buf[32];

        if (request->transfer_valid) {
            if (units == 0) {
                /* A zero count selects a full 16 MiB transfer. */
                units = 16 * MiB / 32;
            }
            for (i = 0; i < units; i++) {
                hwaddr src = (request->src + i * 32) & 0x1fffffff;
                dc_mem_read(src, buf, sizeof(buf));
                if ((request->dst & 0xff000000) == 0x10000000) {
                    for (j = 0; j < 8; j++) {
                        dreamcast_ta_write(s,
                                           (request->dst & 0x007fffff) +
                                           i * 32 + j * 4,
                                           ldl_le_p(buf + j * 4), 4);
                    }
                } else {
                    hwaddr vram = 0x04000000 |
                                  (request->dst & 0x007fffff);

                    dc_mem_write(vram + i * 32, buf, sizeof(buf));
                }
            }
        }

        dreamcast_pvr_finish_ta_descriptors(s);
        dreamcast_asic_trigger(s->asic, DC_ASIC_PVR_DMA);
        if (request->transfer_valid) {
            sh7750_dmac_complete(s->sh4, 2, 0, 0);
        }
        request->regs[2] = 0;
        g_free(request);
    }
}

static void dreamcast_pvr_dma_common_write(DreamcastPvr *s, uint32_t *regs,
                                           hwaddr addr, uint64_t val,
                                           unsigned size)
{
    hwaddr reg_addr = addr & ~(hwaddr)3;
    uint32_t *reg = &regs[(reg_addr / 4) & 0x3f];
    uint32_t value = dreamcast_pvr_mmio_merge(*reg, val, addr & 3, size,
                                               target_big_endian());

    *reg = value;
    if (reg_addr == 0x08 && value != 0) {
        uint32_t dar, chcr;
        DreamcastPvrDmaRequest *request = g_new0(DreamcastPvrDmaRequest, 1);

        request->regs = regs;
        request->dst = regs[0];
        request->transfer_valid =
            sh7750_dmac_get_transfer(s->sh4, 2, &request->src, &dar,
                                     &request->units, &chcr);
        g_queue_push_tail(&s->dma_queue, request);
        /* Defer guest-memory access until this MMIO write has returned. */
        qemu_bh_schedule(s->dma_bh);
    }
}

static void dreamcast_pvr_dma_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size)
{
    DreamcastPvr *s = opaque;

    dreamcast_pvr_dma_common_write(s, s->dma_reg, addr, val, size);
}

static void dreamcast_pvr_dma_more_write(void *opaque, hwaddr addr,
                                         uint64_t val, unsigned size)
{
    DreamcastPvr *s = opaque;

    dreamcast_pvr_dma_common_write(s, s->dma_more_reg, addr, val, size);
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
    s->vram_ptr = memory_region_get_ram_ptr(&s->vram);
    memory_region_init_alias(&s->vram_alias, OBJECT(dev), "dreamcast.vram-alt",
                             &s->vram, 0, DC_VRAM_SIZE);
    memory_region_init_alias(&s->vram_copy64, OBJECT(dev),
                             "dreamcast.vram-copy64", &s->vram, 0,
                             DC_VRAM_SIZE);
    memory_region_init_alias(&s->vram_copy32, OBJECT(dev),
                             "dreamcast.vram-copy32", &s->vram, 0,
                             DC_VRAM_SIZE);
    memory_region_init_alias(&s->tex64, OBJECT(dev), "dreamcast.tex64",
                             &s->vram, 0, DC_VRAM_SIZE);
    memory_region_init_alias(&s->tex32, OBJECT(dev), "dreamcast.tex32",
                             &s->vram, 0, DC_VRAM_SIZE);
    s->ta_ram = g_malloc0(DC_TA_SIZE);
    s->ta_valid = g_malloc0(DC_TA_SIZE / 32);
    memory_region_init_io(&s->ta, OBJECT(dev), &dreamcast_ta_ops, s,
                          "dreamcast.ta", DC_TA_SIZE);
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
    sysbus_init_mmio(sbd, &s->tex64);
    sysbus_init_mmio(sbd, &s->tex32);
    sysbus_init_mmio(sbd, &s->ta);
    sysbus_init_mmio(sbd, &s->dma);
    sysbus_init_mmio(sbd, &s->dma_more);

    s->reg[PVRREG_VO_CONTROL / 4] = VO_CONTROL_DEFAULT;
    s->reg[PVRREG_FB_R_SIZE / 4] = 319 | (239 << 10);
    s->reg[PVRREG_FB_R_CTRL / 4] = 0;
    dreamcast_pvr_update_geometry(s);

    s->con = qemu_graphic_console_create(dev, 0, &dreamcast_pvr_ops, s);
    qemu_console_resize(s->con, s->output_width, s->ysize);
    s->invalidate = true;
    g_queue_init(&s->dma_queue);
    s->dma_bh = qemu_bh_new(dreamcast_pvr_dma_bh, s);
    s->frame_start_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->vblank_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                   dreamcast_pvr_vblank_in, s);
    s->vbout_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                  dreamcast_pvr_vblank_out, s);
    dreamcast_pvr_schedule_scanline(s, s->vblank_timer, false);
    dreamcast_pvr_schedule_scanline(s, s->vbout_timer, true);
}

static void dreamcast_pvr_unrealize(DeviceState *dev)
{
    DreamcastPvr *s = DREAMCAST_PVR(dev);

    if (s->vblank_timer) {
        timer_del(s->vblank_timer);
        timer_free(s->vblank_timer);
        s->vblank_timer = NULL;
    }
    if (s->vbout_timer) {
        timer_del(s->vbout_timer);
        timer_free(s->vbout_timer);
        s->vbout_timer = NULL;
    }
    if (s->dma_bh) {
        qemu_bh_delete(s->dma_bh);
        s->dma_bh = NULL;
    }
    g_queue_clear_full(&s->dma_queue, g_free);
    if (s->con) {
        qemu_graphic_console_close(s->con);
        s->con = NULL;
    }
    g_free(s->ta_cmds);
    s->ta_cmds = NULL;
    s->ta_cmdcap = 0;
    g_free(s->ta_valid);
    s->ta_valid = NULL;
    g_free(s->ta_ram);
    s->ta_ram = NULL;
    g_free(s->acc);
    s->acc = NULL;
    g_free(s->wbuf);
    s->wbuf = NULL;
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

DeviceState *dreamcast_pvr_create(DreamcastAsic *asic,
                                  struct SH7750State *sh4)
{
    DeviceState *dev = qdev_new(TYPE_DREAMCAST_PVR);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    dev->id = g_strdup("dreamcast-pvr");
    DREAMCAST_PVR(dev)->asic = asic;
    DREAMCAST_PVR(dev)->sh4 = sh4;
    sysbus_realize_and_unref(sbd, &error_fatal);
    sysbus_mmio_map(sbd, DCPVR_REGISTERS, DC_PVR_REGS_BASE);
    sysbus_mmio_map(sbd, DCPVR_VRAM, DC_VRAM32_BASE);
    sysbus_mmio_map(sbd, DCPVR_VRAM_ALT, DC_VRAM64_BASE);
    sysbus_mmio_map(sbd, DCPVR_VRAM_COPY64, 0x06000000);
    sysbus_mmio_map(sbd, DCPVR_VRAM_COPY32, 0x07000000);
    sysbus_mmio_map(sbd, DCPVR_TEX64, 0x11000000);
    sysbus_mmio_map(sbd, DCPVR_TEX32, 0x13000000);
    sysbus_mmio_map(sbd, DCPVR_TA, DC_TA_BASE);
    sysbus_mmio_map(sbd, DCPVR_DMA, DC_PVR_DMA_BASE);
    sysbus_mmio_map(sbd, DCPVR_DMA_MORE, DC_PVR_DMA_MORE);
    return dev;
}

QemuConsole *dreamcast_pvr_console(DeviceState *dev)
{
    return DREAMCAST_PVR(dev)->con;
}

