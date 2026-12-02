/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/sh4/dreamcast-aica.h"

static void test_pitch_step(void)
{
    g_assert_cmpuint(dreamcast_aica_pitch_step(0), ==, 0x1000);
    g_assert_cmpuint(dreamcast_aica_pitch_step(1 << 11), ==, 0x2000);
    g_assert_cmpuint(dreamcast_aica_pitch_step(0xf << 11), ==, 0x0800);
    g_assert_cmpuint(dreamcast_aica_pitch_step(0x3ff), ==, 0x1ffc);
}

static void test_total_level_index(void)
{
    g_assert_cmpuint(dreamcast_aica_total_level_index(0x00ff), ==, 0xff);
    g_assert_cmpuint(dreamcast_aica_total_level_index(0xff00), ==, 0x00);
}

static void test_pcm_sample_and_interpolation(void)
{
    const uint8_t ram[] = {
        0x00, 0x80, 0xff, 0x7f, 0x80, 0x7f,
    };

    g_assert_cmpint(dreamcast_aica_pcm_sample(ram, sizeof(ram), 0, 0, false),
                    ==, INT16_MIN);
    g_assert_cmpint(dreamcast_aica_pcm_sample(ram, sizeof(ram), 0, 1, false),
                    ==, INT16_MAX);
    g_assert_cmpint(dreamcast_aica_pcm_sample(ram, sizeof(ram), 4, 0, true),
                    ==, INT16_MIN);
    g_assert_cmpint(dreamcast_aica_interpolate(INT16_MIN, INT16_MAX, 0x800),
                    ==, -1);
    g_assert_cmpint(dreamcast_aica_pcm_sample(ram, sizeof(ram), 5, 0, false),
                    ==, 0);
}

static void test_looping_and_sample_end(void)
{
    uint64_t phase = (2ULL << DREAMCAST_AICA_PHASE_SHIFT) | 0x800;

    g_assert_true(dreamcast_aica_advance(&phase, 0x1000, 1, 3, true));
    g_assert_cmpuint(phase, ==,
                     (1ULL << DREAMCAST_AICA_PHASE_SHIFT) | 0x800);

    phase = 2ULL << DREAMCAST_AICA_PHASE_SHIFT;
    g_assert_false(dreamcast_aica_advance(&phase, 0x1000, 0, 3, false));
    g_assert_cmpuint(phase, ==, 2ULL << DREAMCAST_AICA_PHASE_SHIFT);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/dreamcast/aica/pitch-step", test_pitch_step);
    g_test_add_func("/dreamcast/aica/total-level-index",
                    test_total_level_index);
    g_test_add_func("/dreamcast/aica/pcm-sample", test_pcm_sample_and_interpolation);
    g_test_add_func("/dreamcast/aica/looping", test_looping_and_sample_end);
    return g_test_run();
}
