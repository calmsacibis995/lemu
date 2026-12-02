/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/sh4/dreamcast-pvr.h"

static void test_color_expansion(void)
{
    g_assert_cmpuint(dreamcast_pvr_expand5(0), ==, 0);
    g_assert_cmpuint(dreamcast_pvr_expand5(31), ==, 255);
    g_assert_cmpuint(dreamcast_pvr_expand5(1), ==, 8);
    g_assert_cmpuint(dreamcast_pvr_expand6(0), ==, 0);
    g_assert_cmpuint(dreamcast_pvr_expand6(63), ==, 255);
    g_assert_cmpuint(dreamcast_pvr_expand6(1), ==, 4);
    g_assert_cmpuint(dreamcast_pvr_render_bpp(0), ==, 2);
    g_assert_cmpuint(dreamcast_pvr_render_bpp(2), ==, 3);
    g_assert_cmpuint(dreamcast_pvr_render_bpp(3), ==, 4);
}

static void test_framebuffer_pack_modes(void)
{
    uint32_t color = 0xff123456;

    g_assert_cmphex(dreamcast_pvr_framebuffer_pixel(color, 0, 0), ==,
                    0x08ca);
    g_assert_cmphex(dreamcast_pvr_framebuffer_pixel(color, 1, 1), ==,
                    0x11aa);
    g_assert_cmphex(dreamcast_pvr_framebuffer_pixel(color, 0, 2), ==,
                    0x00103050);
    g_assert_cmphex(dreamcast_pvr_framebuffer_pixel(color, 0, 3), ==,
                    0x00103050);
    g_assert_cmphex(dreamcast_pvr_framebuffer_pixel(color, 1, 2), ==,
                    0x00103450);
    g_assert_cmphex(dreamcast_pvr_framebuffer_pixel(color, 2, 2), ==,
                    0x00103050);
    g_assert_cmphex(dreamcast_pvr_framebuffer_pixel(color, 4, 2), ==,
                    0x00123456);
}

static void test_vertex_packet_size(void)
{
    g_assert_cmpuint(dreamcast_pvr_vertex_packet_words(4, 0, 8), ==, 8);
    g_assert_cmpuint(dreamcast_pvr_vertex_packet_words(4, 0, 16), ==, 16);
    g_assert_cmpuint(dreamcast_pvr_vertex_packet_words(5, 0, 8), ==, 16);
    g_assert_cmpuint(dreamcast_pvr_vertex_packet_words(4, 1, 8), ==, 16);
    g_assert_cmpuint(dreamcast_pvr_vertex_packet_words(4, 3, 8), ==, 16);
}

static void test_polygon_header_packet_size(void)
{
    g_assert_cmpuint(dreamcast_pvr_polygon_header_words(0, 16), ==, 16);
    g_assert_cmpuint(dreamcast_pvr_polygon_header_words(1, 16), ==, 8);
    g_assert_cmpuint(dreamcast_pvr_polygon_header_words(2, 16), ==, 16);
    g_assert_cmpuint(dreamcast_pvr_polygon_header_words(3, 16), ==, 8);
    g_assert_cmpuint(dreamcast_pvr_polygon_header_words(4, 16), ==, 16);
}

static void test_uv16_expansion(void)
{
    g_assert_cmpfloat(dreamcast_pvr_uv16(0x3f80), ==, 1.0f);
    g_assert_cmpfloat(dreamcast_pvr_uv16(0x4000), ==, 2.0f);
    g_assert_cmpfloat(dreamcast_pvr_uv16(0xbf80), ==, -1.0f);
}

static void test_color_interpolation(void)
{
    g_assert_cmpuint(dreamcast_pvr_float_color(0.5f), ==, 128);
    g_assert_cmpuint(dreamcast_pvr_float_color(1.0f), ==, 255);
    g_assert_cmpuint(dreamcast_pvr_float_color(-0.5f), ==, 0);
    g_assert_cmpuint(dreamcast_pvr_scale_color(128, 2.0f), ==, 255);
    g_assert_cmpuint(dreamcast_pvr_scale_color(128, 0.5f), ==, 64);
    g_assert_cmpuint(dreamcast_pvr_scale_color(128, -1.0f), ==, 0);
}

static void test_palette_formats(void)
{
    g_assert_cmphex(dreamcast_pvr_palette_color(0xfc00, 0), ==, 0xffff0000);
    g_assert_cmphex(dreamcast_pvr_palette_color(0xf800, 1), ==, 0xffff0000);
    g_assert_cmphex(dreamcast_pvr_palette_color(0xffff, 2), ==, 0xffffffff);
    g_assert_cmphex(dreamcast_pvr_palette_color(0x80402010, 3), ==,
                    0x80402010);
}

static void test_direct_texture_formats(void)
{
    g_assert_cmphex(dreamcast_pvr_texel_color(0x001f, 0, true), ==,
                    0x000000f8);
    g_assert_cmphex(dreamcast_pvr_texel_color(0x801f, 0, true), ==,
                    0xff0000f8);
    g_assert_cmphex(dreamcast_pvr_texel_color(0x001f, 0, false), ==,
                    0x000000ff);
    g_assert_cmphex(dreamcast_pvr_texel_color(0x001f, 1, true), ==,
                    0xff0000f8);
    g_assert_cmphex(dreamcast_pvr_texel_color(0xffff, 2, true), ==,
                    0xf0f0f0f0);
    g_assert_cmphex(dreamcast_pvr_texel_color(0xffff, 2, false), ==,
                    0xffffffff);
}

static void test_blend_arithmetic(void)
{
    g_assert_cmphex(dreamcast_pvr_blend_color(0xffffffff, 0xffffffff), ==,
                    0xfefefefe);
    g_assert_cmphex(dreamcast_pvr_blend_inverse_color(0xffffffff, 0), ==,
                    0xffffffff);
    g_assert_cmphex(dreamcast_pvr_blend_alpha(0xffffffff, 0x80000000), ==,
                    0x7f7f7f7f);
    g_assert_cmphex(dreamcast_pvr_blend_inverse_alpha(0xffffffff,
                                                      0xff000000), ==, 0);
    g_assert_cmphex(dreamcast_pvr_blend_add(0x80808080, 0x80808080), ==,
                    0xffffffff);
    g_assert_cmphex(dreamcast_pvr_blend_add_rgb(0xff808080, 0x00808080), ==,
                    0x00ffffff);
}

static void test_rectangular_texture_dilation(void)
{
    g_assert_cmpuint(dreamcast_pvr_dilate(5, 3, false), ==, 17);
    g_assert_cmpuint(dreamcast_pvr_dilate(5, 3, true), ==, 34);
    g_assert_cmpuint(dreamcast_pvr_dilate(13, 3, false), ==, 81);
    g_assert_cmpuint(dreamcast_pvr_dilate(13, 3, true), ==, 98);
}

static void test_mipmap_offsets(void)
{
    g_assert_cmpuint(dreamcast_pvr_mipmap_offset(0, false, 0), ==, 0x30);
    g_assert_cmpuint(dreamcast_pvr_mipmap_offset(5, false, 0), ==, 0x0c);
    g_assert_cmpuint(dreamcast_pvr_mipmap_offset(6, false, 0), ==, 0x18);
    g_assert_cmpuint(dreamcast_pvr_mipmap_offset(1, true, 0), ==, 0x06);
    g_assert_cmpuint(dreamcast_pvr_mipmap_offset(3, false, 0), ==, 0);
}

static void test_wbuffer_compare(void)
{
    g_assert_true(dreamcast_pvr_wbuffer_pass(1.0f, 0.0f));
    g_assert_true(dreamcast_pvr_wbuffer_pass(0.5f, 0.5f));
    g_assert_false(dreamcast_pvr_wbuffer_pass(0.25f, 0.5f));
}

static void test_mmio_subword_access(void)
{
    uint32_t value = 0x11223344;

    g_assert_cmphex(dreamcast_pvr_mmio_read(value, 1, 1, false), ==, 0x33);
    g_assert_cmphex(dreamcast_pvr_mmio_read(value, 0, 2, true), ==, 0x1122);
    g_assert_cmphex(dreamcast_pvr_mmio_merge(value, 0xaa, 1, 1, false), ==,
                    0x1122aa44);
    g_assert_cmphex(dreamcast_pvr_mmio_merge(value, 0xbeef, 0, 2, true), ==,
                    0xbeef3344);
}

static void test_framebuffer_geometry(void)
{
    uint32_t size = 319 | (239 << 10);

    g_assert_cmpuint(dreamcast_pvr_fb_width(size), ==, 640);
    g_assert_cmpuint(dreamcast_pvr_fb_height(size), ==, 483);
}

static void test_background_offset(void)
{
    g_assert_cmpuint(dreamcast_pvr_background_offset(0x00a12345, 0x00001007),
                     ==, 0x00a00818);
}

static void test_video_timing(void)
{
    DreamcastPvrTiming ntsc = dreamcast_pvr_timing(1 << 6,
                                                   857 | (262 << 16));
    DreamcastPvrTiming pal = dreamcast_pvr_timing(2 << 6,
                                                  863 | (312 << 16));
    DreamcastPvrTiming ntsc_interlaced =
        dreamcast_pvr_timing((1 << 6) | (1 << 4), 857 | (524 << 16));
    DreamcastPvrTiming fallback = dreamcast_pvr_timing(0, 0);

    g_assert_cmpuint(ntsc.pixel_clock, ==, 13458568);
    g_assert_cmpuint(ntsc.htotal, ==, 857);
    g_assert_cmpuint(ntsc.vtotal, ==, 262);
    g_assert_cmpuint(ntsc.frame_period_ns, >, 16600000);
    g_assert_cmpuint(ntsc.frame_period_ns, <, 16700000);
    g_assert_cmpuint(pal.frame_period_ns, ==, 20000000);
    g_assert_cmpuint(ntsc_interlaced.pixel_clock, ==, 26917136);
    g_assert_cmpuint(ntsc_interlaced.frame_period_ns, ==,
                     ntsc.frame_period_ns);
    g_assert_cmpuint(fallback.frame_period_ns, ==, 1000000000ULL / 60);
}

static void test_yuv422_luma_selection(void)
{
    uint16_t yuv0 = (100 << 8) | 128;
    uint16_t yuv1 = (200 << 8) | 128;

    g_assert_cmphex(dreamcast_pvr_yuv422(yuv0, yuv1, 0), ==, 0xff646464);
    g_assert_cmphex(dreamcast_pvr_yuv422(yuv0, yuv1, 1), ==, 0xffc8c8c8);
    g_assert_cmphex(dreamcast_pvr_yuv422(0xff00, 0x00ff, 0), ==, 0xffffd400);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/dreamcast/pvr/color-expansion", test_color_expansion);
    g_test_add_func("/dreamcast/pvr/framebuffer-pack-modes",
                    test_framebuffer_pack_modes);
    g_test_add_func("/dreamcast/pvr/vertex-packet-size",
                    test_vertex_packet_size);
    g_test_add_func("/dreamcast/pvr/polygon-header-packet-size",
                    test_polygon_header_packet_size);
    g_test_add_func("/dreamcast/pvr/uv16-expansion", test_uv16_expansion);
    g_test_add_func("/dreamcast/pvr/color-interpolation",
                    test_color_interpolation);
    g_test_add_func("/dreamcast/pvr/palette-formats", test_palette_formats);
    g_test_add_func("/dreamcast/pvr/direct-texture-formats",
                    test_direct_texture_formats);
    g_test_add_func("/dreamcast/pvr/blend-arithmetic",
                    test_blend_arithmetic);
    g_test_add_func("/dreamcast/pvr/rectangular-texture-dilation",
                    test_rectangular_texture_dilation);
    g_test_add_func("/dreamcast/pvr/mipmap-offsets", test_mipmap_offsets);
    g_test_add_func("/dreamcast/pvr/wbuffer-compare", test_wbuffer_compare);
    g_test_add_func("/dreamcast/pvr/mmio-subword-access",
                    test_mmio_subword_access);
    g_test_add_func("/dreamcast/pvr/framebuffer-geometry",
                    test_framebuffer_geometry);
    g_test_add_func("/dreamcast/pvr/background-offset",
                    test_background_offset);
    g_test_add_func("/dreamcast/pvr/video-timing", test_video_timing);
    g_test_add_func("/dreamcast/pvr/yuv422-luma", test_yuv422_luma_selection);
    return g_test_run();
}
