/*
 * PowerVR2 pixel-format helpers based on MAME's PowerVR2 implementation.
 *
 * Copyright (C) Olivier Galibert
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HW_SH4_DREAMCAST_PVR_H
#define HW_SH4_DREAMCAST_PVR_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static inline bool dreamcast_pvr_wbuffer_pass(float incoming, float stored)
{
    return incoming >= stored;
}

static inline uint32_t dreamcast_pvr_mmio_read(uint32_t value,
                                                unsigned int offset,
                                                unsigned int size,
                                                bool big_endian)
{
    unsigned int shift = (big_endian ? 4 - offset - size : offset) * 8;
    uint32_t mask = size == 4 ? UINT32_MAX : (1U << (size * 8)) - 1;

    return (value >> shift) & mask;
}

static inline uint32_t dreamcast_pvr_mmio_merge(uint32_t old_value,
                                                 uint64_t value,
                                                 unsigned int offset,
                                                 unsigned int size,
                                                 bool big_endian)
{
    unsigned int shift = (big_endian ? 4 - offset - size : offset) * 8;
    uint32_t mask = size == 4 ? UINT32_MAX : (1U << (size * 8)) - 1;

    mask <<= shift;
    return (old_value & ~mask) | (((uint32_t)value << shift) & mask);
}

static inline uint8_t dreamcast_pvr_float_color(float value)
{
    if (!(value > 0.0f)) {
        return 0;
    }
    if (value >= 1.0f) {
        return 255;
    }
    return (uint8_t)(value * 256.0f);
}

static inline uint8_t dreamcast_pvr_scale_color(uint8_t color, float scale)
{
    float value = color * scale;

    if (!(value > 0.0f)) {
        return 0;
    }
    if (value >= 255.0f) {
        return 255;
    }
    return (uint8_t)value;
}

static inline float dreamcast_pvr_uv16(uint16_t value)
{
    uint32_t bits = (uint32_t)value << 16;
    float result;

    memcpy(&result, &bits, sizeof(result));
    return result;
}

static inline unsigned int dreamcast_pvr_dilate(unsigned int value,
                                                unsigned int bits,
                                                bool odd)
{
    unsigned int result = (value & ~((1U << bits) - 1)) << bits;
    unsigned int i;

    for (i = 0; i < bits; i++) {
        result |= ((value >> i) & 1) << (i * 2 + (odd ? 1 : 0));
    }
    return result;
}

typedef struct DreamcastPvrTiming {
    uint32_t htotal;
    uint32_t vtotal;
    uint64_t pixel_clock;
    uint64_t frame_period_ns;
} DreamcastPvrTiming;

static inline DreamcastPvrTiming dreamcast_pvr_timing(uint32_t spg_control,
                                                       uint32_t spg_load)
{
    static const uint32_t clocks[4] = {
        26944080, 13458568, 13462800, 26944080,
    };
    DreamcastPvrTiming timing = {
        .htotal = spg_load & 0x3ff,
        .vtotal = (spg_load >> 16) & 0x3ff,
    };

    if (!timing.htotal || !timing.vtotal) {
        timing.htotal = 857;
        timing.vtotal = 263;
        timing.pixel_clock = (uint64_t)timing.htotal * timing.vtotal * 60;
        timing.frame_period_ns = 1000000000ULL / 60;
        return timing;
    }

    timing.pixel_clock = clocks[(spg_control >> 6) & 3];
    if (spg_control & (1 << 4)) {
        timing.pixel_clock *= 2;
    }
    timing.frame_period_ns =
        (uint64_t)timing.htotal * timing.vtotal * 1000000000ULL /
        timing.pixel_clock;
    return timing;
}

static inline uint8_t dreamcast_pvr_expand5(uint16_t value)
{
    value &= 0x1f;
    return (value << 3) | (value >> 2);
}

static inline uint8_t dreamcast_pvr_expand6(uint16_t value)
{
    value &= 0x3f;
    return (value << 2) | (value >> 4);
}

static inline uint32_t dreamcast_pvr_palette_color(uint32_t value,
                                                    unsigned int format)
{
    uint16_t color = value;

    switch (format & 3) {
    case 0:
        return ((color & 0x8000) ? 0xff000000u : 0) |
               ((uint32_t)dreamcast_pvr_expand5(color >> 10) << 16) |
               ((uint32_t)dreamcast_pvr_expand5(color >> 5) << 8) |
               dreamcast_pvr_expand5(color);
    case 1:
        return 0xff000000u |
               ((uint32_t)dreamcast_pvr_expand5(color >> 11) << 16) |
               ((uint32_t)dreamcast_pvr_expand6(color >> 5) << 8) |
               dreamcast_pvr_expand5(color);
    case 2:
        return ((uint32_t)((color >> 12) * 17) << 24) |
               ((uint32_t)(((color >> 8) & 0xf) * 17) << 16) |
               ((uint32_t)(((color >> 4) & 0xf) * 17) << 8) |
               ((color & 0xf) * 17);
    default:
        return value;
    }
}

static inline uint32_t dreamcast_pvr_texel_color(uint16_t color,
                                                  unsigned int format,
                                                  bool linear)
{
    switch (format) {
    case 0:
        if (linear) {
            return ((color & 0x8000) ? 0xff000000u : 0) |
                   ((color << 9) & 0x00f80000u) |
                   ((color << 6) & 0x0000f800u) |
                   ((color << 3) & 0x000000f8u);
        }
        return ((color & 0x8000) ? 0xff000000u : 0) |
               ((uint32_t)dreamcast_pvr_expand5(color >> 10) << 16) |
               ((uint32_t)dreamcast_pvr_expand5(color >> 5) << 8) |
               dreamcast_pvr_expand5(color);
    case 1:
        if (linear) {
            return 0xff000000u | ((color << 8) & 0x00f80000u) |
                   ((color << 5) & 0x0000fc00u) |
                   ((color << 3) & 0x000000f8u);
        }
        return 0xff000000u |
               ((uint32_t)dreamcast_pvr_expand5(color >> 11) << 16) |
               ((uint32_t)dreamcast_pvr_expand6(color >> 5) << 8) |
               dreamcast_pvr_expand5(color);
    case 2:
        if (linear) {
            return ((uint32_t)(color << 16) & 0xf0000000u) |
                   ((uint32_t)(color << 12) & 0x00f00000u) |
                   ((uint32_t)(color << 8) & 0x0000f000u) |
                   ((uint32_t)(color << 4) & 0x000000f0u);
        }
        return ((uint32_t)((color >> 12) * 17) << 24) |
               ((uint32_t)(((color >> 8) & 0xf) * 17) << 16) |
               ((uint32_t)(((color >> 4) & 0xf) * 17) << 8) |
               ((color & 0xf) * 17);
    default:
        return color | 0xff000000u;
    }
}

static inline uint32_t dreamcast_pvr_blend_color(uint32_t a, uint32_t b)
{
    uint32_t result = 0;
    unsigned int shift;

    for (shift = 0; shift < 32; shift += 8) {
        unsigned int channel_a = (a >> shift) & 0xff;
        unsigned int channel_b = (b >> shift) & 0xff;

        result |= (channel_a * channel_b >> 8) << shift;
    }
    return result;
}

static inline uint32_t dreamcast_pvr_blend_inverse_color(uint32_t a,
                                                          uint32_t b)
{
    uint32_t result = 0;
    unsigned int shift;

    for (shift = 0; shift < 32; shift += 8) {
        unsigned int channel_a = (a >> shift) & 0xff;
        unsigned int channel_b = (b >> shift) & 0xff;

        result |= (channel_a * (0x100 - channel_b) >> 8) << shift;
    }
    return result;
}

static inline uint32_t dreamcast_pvr_blend_alpha(uint32_t color,
                                                  uint32_t alpha)
{
    unsigned int factor = (alpha >> 24) & 0xff;
    uint32_t result = 0;
    unsigned int shift;

    for (shift = 0; shift < 32; shift += 8) {
        result |= (((color >> shift) & 0xff) * factor >> 8) << shift;
    }
    return result;
}

static inline uint32_t dreamcast_pvr_blend_inverse_alpha(uint32_t color,
                                                          uint32_t alpha)
{
    unsigned int factor = 0x100 - ((alpha >> 24) & 0xff);
    uint32_t result = 0;
    unsigned int shift;

    for (shift = 0; shift < 32; shift += 8) {
        result |= (((color >> shift) & 0xff) * factor >> 8) << shift;
    }
    return result;
}

static inline uint32_t dreamcast_pvr_blend_add(uint32_t a, uint32_t b)
{
    uint32_t result = 0;
    unsigned int shift;

    for (shift = 0; shift < 32; shift += 8) {
        unsigned int channel = ((a >> shift) & 0xff) +
                               ((b >> shift) & 0xff);

        result |= (channel > 0xff ? 0xff : channel) << shift;
    }
    return result;
}

static inline uint32_t dreamcast_pvr_blend_add_rgb(uint32_t a, uint32_t b)
{
    return dreamcast_pvr_blend_add(a & 0x00ffffff, b & 0x00ffffff) &
           0x00ffffff;
}

static inline unsigned int dreamcast_pvr_mipmap_offset(unsigned int format,
                                                        bool vq,
                                                        unsigned int size)
{
    static const unsigned int mipmap_4_8_offset[8] = {
        0x18, 0x58, 0x158, 0x558, 0x1558, 0x5558, 0x15558, 0x55558,
    };
    static const unsigned int mipmap_np_offset[8] = {
        0x30, 0xb0, 0x2b0, 0xab0, 0x2ab0, 0xaab0, 0x2aab0, 0xaaab0,
    };
    static const unsigned int mipmap_vq_offset[8] = {
        0x6, 0x16, 0x56, 0x156, 0x556, 0x1556, 0x5556, 0x15556,
    };

    size &= 7;
    if (vq) {
        return mipmap_vq_offset[size];
    }
    switch (format) {
    case 0:
    case 1:
    case 2:
        return mipmap_np_offset[size];
    case 5:
        return mipmap_4_8_offset[size] >> 1;
    case 6:
        return mipmap_4_8_offset[size];
    default:
        return 0;
    }
}

static inline unsigned int dreamcast_pvr_fb_width(uint32_t size)
{
    return ((size & 0x3ff) + 1) * 2;
}

static inline unsigned int dreamcast_pvr_fb_height(uint32_t size)
{
    return (((size >> 10) & 0x3ff) + 2) * 2 + 1;
}

static inline unsigned int dreamcast_pvr_render_bpp(unsigned int mode)
{
    switch (mode & 3) {
    default:
    case 0:
    case 1:
        return 2;
    case 2:
        return 3;
    case 3:
        return 4;
    }
}

static inline uint32_t dreamcast_pvr_framebuffer_pixel(uint32_t color,
                                                        unsigned int packmode,
                                                        unsigned int depth)
{
    unsigned int r = (color >> 16) & 0xff;
    unsigned int g = (color >> 8) & 0xff;
    unsigned int b = color & 0xff;
    bool rgb565 = packmode == 1;

    switch (depth & 3) {
    case 0:
        return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    case 1:
        return ((r >> 3) << 11) |
               ((g >> (rgb565 ? 2 : 3)) << 5) | (b >> 3);
    case 2:
    case 3:
        if (packmode == 2) {
            return color & 0x00f0f0f0;
        }
        if (packmode <= 3) {
            return color & (rgb565 ? 0x00f8fcf8 : 0x00f8f8f8);
        }
        return color & 0x00ffffff;
    default:
        g_assert_not_reached();
    }
}

static inline unsigned int dreamcast_pvr_vertex_packet_words(
    unsigned int global_type, unsigned int list, unsigned int configured_words)
{
    if (global_type == 5 || list == 1 || list == 3) {
        return 16;
    }
    return configured_words;
}

static inline unsigned int dreamcast_pvr_polygon_header_words(
    unsigned int list, unsigned int configured_words)
{
    return list == 1 || list == 3 ? 8 : configured_words;
}

static inline unsigned int dreamcast_pvr_background_offset(uint32_t param_base,
                                                            uint32_t backgnd_t)
{
    return (param_base & 0x00f00000) +
           ((backgnd_t & 0x00fffff8) >> 1) + 6 * sizeof(uint32_t);
}

static inline uint32_t dreamcast_pvr_yuv422(uint16_t yuv0, uint16_t yuv1,
                                             unsigned int pixel)
{
    int u = 11 * ((yuv0 & 0xff) - 128);
    int v = 11 * ((yuv1 & 0xff) - 128);
    int y = ((pixel & 1) ? yuv1 : yuv0) >> 8;
    int r = y + v / 8;
    int g = y - u / 32 - v / 16;
    int b = y + (3 * u) / 16;

    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    return 0xff000000u | (r << 16) | (g << 8) | b;
}

#endif
