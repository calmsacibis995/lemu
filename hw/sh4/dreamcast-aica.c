/*
 * Sega Dreamcast AICA PCM audio emulation.
 *
 * AICA register and voice behavior follows MAME's AICA device.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "qemu/osdep.h"
#include <math.h>
#include "hw/sh4/dreamcast-aica.h"
#include "qemu/error-report.h"
#include "qemu/audio.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "migration/vmstate.h"

#define AICA_SAMPLE_RATE 44100
#define AICA_FRAME_BYTES (2 * sizeof(int16_t))

struct DreamcastAica {
    SysBusDevice parent_obj;

    MemoryRegion regs_region;
    MemoryRegion ram_region;
    MemoryRegion ram_mirror;
    uint8_t regs[DREAMCAST_AICA_REG_SIZE];
    uint8_t *ram;

    AudioBackend *audio_be;
    SWVoiceOut *voice;
    int16_t *mixbuf;
    size_t mixbuf_frames;

    uint64_t phase[DREAMCAST_AICA_VOICES];
    uint32_t step[DREAMCAST_AICA_VOICES];
    uint8_t active[DREAMCAST_AICA_VOICES];
    float total_level[256];
    float send_level[16];
    float master_level[16];
    float pan_left[32];
    float pan_right[32];
    bool warned_unsupported_format;
};

static uint16_t aica_reg16(DreamcastAica *s, unsigned int offset)
{
    return lduw_le_p(&s->regs[offset]);
}

static float aica_db_gain(float db)
{
    return powf(10.0f, db / 20.0f);
}

static void aica_init_gains(DreamcastAica *s)
{
    static const float send_db[16] = {
        -1000000.0f, -42.0f, -39.0f, -36.0f,
        -33.0f, -30.0f, -27.0f, -24.0f,
        -21.0f, -18.0f, -15.0f, -12.0f,
        -9.0f, -6.0f, -3.0f, 0.0f,
    };
    static const float total_db[8] = {
        0.4f, 0.8f, 1.5f, 3.0f, 6.0f, 12.0f, 24.0f, 48.0f,
    };
    static const float pan_db[4] = { 3.0f, 6.0f, 12.0f, 24.0f };
    unsigned int i, bit;

    for (i = 0; i < ARRAY_SIZE(s->send_level); i++) {
        s->send_level[i] = aica_db_gain(send_db[i]);
        s->master_level[i] = s->send_level[i];
    }
    for (i = 0; i < ARRAY_SIZE(s->total_level); i++) {
        float db = 0.0f;

        for (bit = 0; bit < ARRAY_SIZE(total_db); bit++) {
            if (i & (1 << bit)) {
                db -= total_db[bit];
            }
        }
        s->total_level[i] = aica_db_gain(db);
    }
    for (i = 0; i < ARRAY_SIZE(s->pan_left); i++) {
        unsigned int side = i < 16 ? 0 : 1;
        unsigned int attenuation = i & 0xf;
        float db = 0.0f;

        for (bit = 0; bit < ARRAY_SIZE(pan_db); bit++) {
            if (attenuation & (1 << bit)) {
                db -= pan_db[bit];
            }
        }
        if (attenuation == 0xf) {
            db = -1000000.0f;
        }
        s->pan_left[i] = side ? 1.0f : aica_db_gain(db);
        s->pan_right[i] = side ? aica_db_gain(db) : 1.0f;
    }
}

static uint32_t aica_sample_address(DreamcastAica *s, unsigned int slot)
{
    unsigned int base = slot * 0x80;
    uint16_t control = aica_reg16(s, base);

    return ((control & 0x7f) << 16) | aica_reg16(s, base + 4);
}

static void aica_start_slots(DreamcastAica *s)
{
    unsigned int i;

    for (i = 0; i < DREAMCAST_AICA_VOICES; i++) {
        unsigned int base = i * 0x80;
        uint16_t control = aica_reg16(s, base);

        if (control & 0x4000) {
            if (!s->active[i]) {
                s->phase[i] = 0;
                s->step[i] = dreamcast_aica_pitch_step(
                    aica_reg16(s, base + 0x18));
                s->active[i] = 1;
            }
            if (((control >> 7) & 3) >= 2 &&
                !s->warned_unsupported_format) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "dreamcast-aica: ADPCM voice formats are not "
                              "implemented\n");
                s->warned_unsupported_format = true;
            }
        } else {
            s->active[i] = 0;
        }
    }
}

static void aica_reg_write(DreamcastAica *s, unsigned int offset)
{
    unsigned int slot, slot_reg;
    uint16_t control;

    if (offset >= 0x2000) {
        return;
    }
    slot = offset / 0x80;
    slot_reg = offset & 0x7f;
    if (slot_reg == 0 || slot_reg == 1) {
        control = aica_reg16(s, slot * 0x80);
        if (control & 0x8000) {
            aica_start_slots(s);
            stw_le_p(&s->regs[slot * 0x80], control & ~0x8000);
        }
    } else if (slot_reg == 0x18 || slot_reg == 0x19) {
        s->step[slot] = dreamcast_aica_pitch_step(
            aica_reg16(s, slot * 0x80 + 0x18));
    }
}

static int16_t aica_voice_sample(DreamcastAica *s, unsigned int slot)
{
    unsigned int base = slot * 0x80;
    uint16_t control = aica_reg16(s, base);
    uint16_t loop_start = aica_reg16(s, base + 8);
    uint16_t loop_end = aica_reg16(s, base + 0xc);
    unsigned int format = (control >> 7) & 3;
    bool pcm8 = format == 1;
    bool looping = (control & 0x0200) != 0;
    uint64_t phase = s->phase[slot];
    uint32_t sample = phase >> DREAMCAST_AICA_PHASE_SHIFT;
    uint32_t next_sample = sample + 1;
    uint32_t fraction = phase & 0xfff;
    uint32_t address;
    int16_t first, second;

    if ((control & 0x0400) || format >= 2 || !loop_end) {
        return 0;
    }

    if (looping && loop_end > loop_start && next_sample >= loop_end) {
        next_sample = loop_start + (next_sample - loop_end) %
                      (loop_end - loop_start);
    }
    address = aica_sample_address(s, slot);
    first = dreamcast_aica_pcm_sample(s->ram, DREAMCAST_AICA_RAM_SIZE,
                                      address, sample, pcm8);
    second = dreamcast_aica_pcm_sample(s->ram, DREAMCAST_AICA_RAM_SIZE,
                                       address, next_sample, pcm8);
    return dreamcast_aica_interpolate(first, second, fraction);
}

static void aica_render(DreamcastAica *s, int16_t *buffer, size_t frames)
{
    unsigned int frame, slot;
    float master = s->master_level[aica_reg16(s, 0x2800) & 0xf];

    for (frame = 0; frame < frames; frame++) {
        float left = 0.0f;
        float right = 0.0f;

        for (slot = 0; slot < DREAMCAST_AICA_VOICES; slot++) {
            unsigned int base;
            uint16_t control, total, output;
            unsigned int format, pan, level;
            int16_t sample;
            bool looping;

            if (!s->active[slot]) {
                continue;
            }
            base = slot * 0x80;
            control = aica_reg16(s, base);
            format = (control >> 7) & 3;
            if (format >= 2 || (control & 0x0400)) {
                continue;
            }

            sample = aica_voice_sample(s, slot);
            total = aica_reg16(s, base + 0x28);
            output = aica_reg16(s, base + 0x24);
            pan = output & 0x1f;
            level = (output >> 8) & 0xf;
            left += sample * s->total_level[
                    dreamcast_aica_total_level_index(total)] *
                    s->send_level[level] * s->pan_left[pan];
            right += sample * s->total_level[
                     dreamcast_aica_total_level_index(total)] *
                     s->send_level[level] * s->pan_right[pan];

            looping = (control & 0x0200) != 0;
            if (!dreamcast_aica_advance(
                    &s->phase[slot], s->step[slot],
                    aica_reg16(s, base + 8), aica_reg16(s, base + 0xc),
                    looping)) {
                s->active[slot] = 0;
            }
        }

        left *= master;
        right *= master;
        buffer[frame * 2] = CLAMP(lrintf(left), INT16_MIN, INT16_MAX);
        buffer[frame * 2 + 1] = CLAMP(lrintf(right), INT16_MIN, INT16_MAX);
    }
}

static void aica_audio_callback(void *opaque, int free_bytes)
{
    DreamcastAica *s = opaque;
    size_t frames;

    if (free_bytes <= 0 || !s->mixbuf) {
        return;
    }
    frames = MIN((size_t)free_bytes / AICA_FRAME_BYTES, s->mixbuf_frames);
    if (!frames) {
        return;
    }
    aica_render(s, s->mixbuf, frames);
    audio_be_write(s->audio_be, s->voice, s->mixbuf,
                   frames * AICA_FRAME_BYTES);
}

static uint64_t aica_read(void *opaque, hwaddr offset, unsigned size)
{
    DreamcastAica *s = opaque;

    switch (size) {
    case 1:
        return s->regs[offset];
    case 2:
        return lduw_le_p(&s->regs[offset]);
    case 4:
        return ldl_le_p(&s->regs[offset]);
    default:
        return 0;
    }
}

static void aica_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    DreamcastAica *s = opaque;
    unsigned int first_reg, last_reg, reg;

    switch (size) {
    case 1:
        s->regs[offset] = value;
        break;
    case 2:
        stw_le_p(&s->regs[offset], value);
        break;
    case 4:
        stl_le_p(&s->regs[offset], value);
        break;
    default:
        return;
    }

    first_reg = offset & ~1;
    last_reg = (offset + size - 1) & ~1;
    for (reg = first_reg; reg <= last_reg; reg += 2) {
        aica_reg_write(s, reg);
    }
}

static const MemoryRegionOps aica_regs_ops = {
    .read = aica_read,
    .write = aica_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = true,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = true,
    },
};

static void dreamcast_aica_reset(DeviceState *dev)
{
    DreamcastAica *s = DREAMCAST_AICA(dev);

    memset(s->regs, 0, sizeof(s->regs));
    memset(s->phase, 0, sizeof(s->phase));
    memset(s->step, 0, sizeof(s->step));
    memset(s->active, 0, sizeof(s->active));
}

static void dreamcast_aica_realize(DeviceState *dev, Error **errp)
{
    DreamcastAica *s = DREAMCAST_AICA(dev);
    struct audsettings as = {
        .freq = AICA_SAMPLE_RATE,
        .nchannels = 2,
        .fmt = AUDIO_FORMAT_S16,
        .big_endian = HOST_BIG_ENDIAN,
    };
    Error *err = NULL;

    if (!audio_be_check(&s->audio_be, &err)) {
        if (err) {
            error_prepend(&err, "dreamcast-aica: ");
            warn_report_err(err);
        }
        return;
    }

    s->voice = audio_be_open_out(s->audio_be, NULL, "dreamcast-aica.out",
                                 s, aica_audio_callback, &as);
    if (!s->voice) {
        error_setg(errp, "dreamcast-aica: could not open audio voice");
        return;
    }
    s->mixbuf_frames =
        audio_be_get_buffer_size_out(s->audio_be, s->voice) / AICA_FRAME_BYTES;
    if (!s->mixbuf_frames) {
        error_setg(errp, "dreamcast-aica: audio backend buffer is empty");
        audio_be_close_out(s->audio_be, s->voice);
        s->voice = NULL;
        return;
    }
    s->mixbuf = g_new0(int16_t, s->mixbuf_frames * 2);
    audio_be_set_active_out(s->audio_be, s->voice, true);
}

static void dreamcast_aica_unrealize(DeviceState *dev)
{
    DreamcastAica *s = DREAMCAST_AICA(dev);

    if (s->voice) {
        audio_be_close_out(s->audio_be, s->voice);
        s->voice = NULL;
    }
    g_free(s->mixbuf);
}

static void dreamcast_aica_init(Object *obj)
{
    DreamcastAica *s = DREAMCAST_AICA(obj);

    memory_region_init_io(&s->regs_region, obj, &aica_regs_ops, s,
                          "dreamcast.aica-regs", DREAMCAST_AICA_REG_SIZE);
    memory_region_init_ram(&s->ram_region, obj, "dreamcast.aica-sound-ram",
                           DREAMCAST_AICA_RAM_SIZE, &error_fatal);
    memory_region_init_alias(&s->ram_mirror, obj,
                             "dreamcast.aica-sound-ram-mirror",
                             &s->ram_region, 0, DREAMCAST_AICA_RAM_SIZE);
    s->ram = memory_region_get_ram_ptr(&s->ram_region);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->regs_region);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->ram_region);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->ram_mirror);
    aica_init_gains(s);
}

static const Property dreamcast_aica_properties[] = {
    DEFINE_AUDIO_PROPERTIES(DreamcastAica, audio_be),
};

static const VMStateDescription vmstate_dreamcast_aica = {
    .name = TYPE_DREAMCAST_AICA,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(regs, DreamcastAica, DREAMCAST_AICA_REG_SIZE),
        VMSTATE_UINT64_ARRAY(phase, DreamcastAica, DREAMCAST_AICA_VOICES),
        VMSTATE_UINT32_ARRAY(step, DreamcastAica, DREAMCAST_AICA_VOICES),
        VMSTATE_UINT8_ARRAY(active, DreamcastAica, DREAMCAST_AICA_VOICES),
        VMSTATE_END_OF_LIST()
    },
};

static void dreamcast_aica_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = dreamcast_aica_realize;
    dc->unrealize = dreamcast_aica_unrealize;
    device_class_set_legacy_reset(dc, dreamcast_aica_reset);
    device_class_set_props(dc, dreamcast_aica_properties);
    dc->vmsd = &vmstate_dreamcast_aica;
    set_bit(DEVICE_CATEGORY_SOUND, dc->categories);
}

static const TypeInfo dreamcast_aica_types[] = {
    {
        .name = TYPE_DREAMCAST_AICA,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(DreamcastAica),
        .instance_init = dreamcast_aica_init,
        .class_init = dreamcast_aica_class_init,
    },
};

DEFINE_TYPES(dreamcast_aica_types)
