/*
 * Sega Dreamcast AICA audio device.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HW_SH4_DREAMCAST_AICA_H
#define HW_SH4_DREAMCAST_AICA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hw/core/sysbus.h"

#define TYPE_DREAMCAST_AICA "dreamcast-aica"
OBJECT_DECLARE_SIMPLE_TYPE(DreamcastAica, DREAMCAST_AICA)

#define DREAMCAST_AICA_REG_SIZE 0x8000
#define DREAMCAST_AICA_RAM_SIZE (2 * 1024 * 1024)
#define DREAMCAST_AICA_VOICES 64
#define DREAMCAST_AICA_PHASE_SHIFT 12

static inline uint32_t dreamcast_aica_pitch_step(uint16_t oct_fns)
{
    int octave = ((oct_fns >> 11) & 0xf);
    uint64_t step = ((oct_fns & 0x3ff) + 0x400) * 4;

    if (octave & 8) {
        octave -= 16;
    }
    if (octave >= 0) {
        step <<= octave;
    } else {
        step >>= -octave;
    }

    return step ? step : 1;
}

static inline unsigned int dreamcast_aica_total_level_index(uint16_t tl)
{
    return tl & 0xff;
}

static inline int16_t dreamcast_aica_pcm_sample(const uint8_t *ram,
                                                 size_t ram_size,
                                                 uint32_t start,
                                                 uint32_t index,
                                                 bool pcm8)
{
    uint64_t address = (uint64_t)start + index * (pcm8 ? 1 : 2);

    if (address >= ram_size || (!pcm8 && address + 1 >= ram_size)) {
        return 0;
    }
    if (pcm8) {
        return (int16_t)(int8_t)ram[address] * 256;
    }
    return (int16_t)(ram[address] | ((uint16_t)ram[address + 1] << 8));
}

static inline int16_t dreamcast_aica_interpolate(int16_t first,
                                                  int16_t second,
                                                  uint32_t fraction)
{
    int32_t mixed = (int32_t)first * (0x1000 - fraction) +
                    (int32_t)second * fraction;

    return mixed >> DREAMCAST_AICA_PHASE_SHIFT;
}

static inline bool dreamcast_aica_advance(uint64_t *phase, uint32_t step,
                                           uint16_t loop_start,
                                           uint16_t loop_end, bool looping)
{
    uint64_t next = *phase + step;
    uint64_t sample = next >> DREAMCAST_AICA_PHASE_SHIFT;

    if (looping && loop_end > loop_start) {
        if (sample >= loop_end) {
            sample = loop_start + (sample - loop_end) %
                     (loop_end - loop_start);
            next = (sample << DREAMCAST_AICA_PHASE_SHIFT) |
                   (next & ((1 << DREAMCAST_AICA_PHASE_SHIFT) - 1));
        }
    } else if (sample >= loop_end) {
        return false;
    }

    *phase = next;
    return true;
}

#endif
