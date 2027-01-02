/*
 * TI AM335x real-time clock
 *
 * It keeps the date in BCD, with a year of two digits. Its second alarm
 * can pull the PMIC_POWER_EN pin low: that is how software turns a
 * BeagleBone off.
 * See the AM335x Technical Reference Manual (SPRUH73), chapter 20.3.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qemu/bcd.h"
#include "qemu/cutils.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "system/rtc.h"
#include "system/system.h"

#define RTC_SECONDS         0x00    /* then minutes ... years, weekday */
#define RTC_WEEKS           0x18
#define RTC_ALARM           0x20    /* seconds ... years */
#define RTC_CTRL            0x40
#define RTC_STATUS          0x44
#define RTC_INTERRUPTS      0x48
#define RTC_OSC             0x54
#define RTC_KICK0R          0x6c
#define RTC_KICK1R          0x70
#define RTC_REVISION        0x74
#define RTC_ALARM2          0x80    /* seconds ... years */
#define RTC_PMIC            0x98
#define RTC_REGS            (0xa0 / 4)

#define KICK0_KEY           0x83e70b13
#define KICK1_KEY           0x95a4f1e0

#define CTRL_RUN            0x01
#define STATUS_RUN          0x02
#define STATUS_ALARM        0x40
#define STATUS_ALARM2       0x80
#define INT_ALARM           0x08
#define INT_ALARM2          0x10
#define PMIC_PWR_ENABLE_EN  (1 << 16)

OBJECT_DECLARE_SIMPLE_TYPE(AM335xRtcState, AM335X_RTC)

struct AM335xRtcState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;                   /* periodic */
    qemu_irq alarm_irq;
    qemu_irq power_en;              /* the PMIC_POWER_EN pin */
    QEMUTimer *timer;

    int64_t base;                   /* the date in seconds since 1970 ... */
    int64_t base_ns;                /* ... at this time */
    uint32_t regs[RTC_REGS];
};

static bool rtc_running(AM335xRtcState *s)
{
    return s->regs[RTC_CTRL / 4] & CTRL_RUN;
}

static int64_t rtc_now(AM335xRtcState *s)
{
    if (!rtc_running(s)) {
        return s->base;
    }
    return s->base + (qemu_clock_get_ns(rtc_clock) - s->base_ns) /
                     NANOSECONDS_PER_SECOND;
}

static void rtc_set(AM335xRtcState *s, int64_t date)
{
    s->base = date;
    s->base_ns = qemu_clock_get_ns(rtc_clock);
}

/* The date in six registers, seconds first. */
static int64_t rtc_from_regs(const uint32_t *r)
{
    struct tm tm = {
        .tm_sec = from_bcd(r[0] & 0x7f),
        .tm_min = from_bcd(r[1] & 0x7f),
        .tm_hour = from_bcd(r[2] & 0x3f),
        .tm_mday = from_bcd(r[3] & 0x3f),
        .tm_mon = from_bcd(r[4] & 0x1f) - 1,
        .tm_year = from_bcd(r[5] & 0xff) + 100,
    };

    return mktimegm(&tm);
}

static void rtc_to_regs(int64_t date, uint32_t *r)
{
    time_t t = date;
    struct tm tm;

    gmtime_r(&t, &tm);
    r[0] = to_bcd(tm.tm_sec);
    r[1] = to_bcd(tm.tm_min);
    r[2] = to_bcd(tm.tm_hour);
    r[3] = to_bcd(tm.tm_mday);
    r[4] = to_bcd(tm.tm_mon + 1);
    r[5] = to_bcd(tm.tm_year % 100);
    r[6] = tm.tm_wday;
}

/* Raise the alarms whose second has come, and wait for the next one. */
static void rtc_update(AM335xRtcState *s)
{
    static const struct {
        int reg, enable, status;
    } alarm[] = {
        { RTC_ALARM, INT_ALARM, STATUS_ALARM },
        { RTC_ALARM2, INT_ALARM2, STATUS_ALARM2 },
    };
    uint32_t enable = s->regs[RTC_INTERRUPTS / 4];
    int64_t now = rtc_now(s);
    int64_t next = INT64_MAX;

    for (int i = 0; rtc_running(s) && i < ARRAY_SIZE(alarm); i++) {
        int64_t when = rtc_from_regs(&s->regs[alarm[i].reg / 4]);

        if (!(enable & alarm[i].enable)) {
            continue;
        }
        if (when == now) {
            s->regs[RTC_STATUS / 4] |= alarm[i].status;
        } else if (when > now) {
            next = MIN(next, when);
        }
    }
    if (next == INT64_MAX) {
        timer_del(s->timer);
    } else {
        timer_mod(s->timer, s->base_ns +
                  MIN(next - s->base, 86400 * 365) * NANOSECONDS_PER_SECOND);
    }

    qemu_set_irq(s->alarm_irq,
                 ((s->regs[RTC_STATUS / 4] & STATUS_ALARM) &&
                  (enable & INT_ALARM)) ||
                 ((s->regs[RTC_STATUS / 4] & STATUS_ALARM2) &&
                  (enable & INT_ALARM2)));
    qemu_set_irq(s->power_en,
                 !((s->regs[RTC_STATUS / 4] & STATUS_ALARM2) &&
                   (s->regs[RTC_PMIC / 4] & PMIC_PWR_ENABLE_EN)));
}

static void rtc_timer(void *opaque)
{
    rtc_update(opaque);
}

static uint64_t rtc_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xRtcState *s = opaque;
    uint32_t date[7];

    switch (offset) {
    case RTC_SECONDS ... RTC_WEEKS:
        rtc_to_regs(rtc_now(s), date);
        return date[offset / 4];
    case RTC_STATUS:
        return s->regs[offset / 4] | (rtc_running(s) ? STATUS_RUN : 0);
    case RTC_KICK0R:
    case RTC_KICK1R:
        return 0;
    case RTC_REVISION:
        return 0x4eb01106;
    default:
        if (offset / 4 < RTC_REGS) {
            return s->regs[offset / 4];
        }
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static bool rtc_unlocked(AM335xRtcState *s)
{
    return s->regs[RTC_KICK0R / 4] == KICK0_KEY &&
           s->regs[RTC_KICK1R / 4] == KICK1_KEY;
}

static void rtc_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    AM335xRtcState *s = opaque;
    uint32_t date[7];

    if (offset / 4 >= RTC_REGS) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return;
    }
    if (offset != RTC_KICK0R && offset != RTC_KICK1R && !rtc_unlocked(s)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to 0x%" HWADDR_PRIx
                      " while locked\n", __func__, offset);
        return;
    }

    switch (offset) {
    case RTC_SECONDS ... RTC_WEEKS - 4:
        rtc_to_regs(rtc_now(s), date);
        date[offset / 4] = value;
        rtc_set(s, rtc_from_regs(date));
        break;
    case RTC_WEEKS:
    case RTC_REVISION:
        return;
    case RTC_CTRL:
        rtc_set(s, rtc_now(s));
        s->regs[offset / 4] = value & 0x7f;
        break;
    case RTC_STATUS:
        s->regs[offset / 4] &= ~(value & (STATUS_ALARM | STATUS_ALARM2));
        break;
    default:
        s->regs[offset / 4] = value;
        break;
    }
    rtc_update(s);
}

static const MemoryRegionOps rtc_ops = {
    .read = rtc_read,
    .write = rtc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void rtc_reset(DeviceState *dev)
{
    AM335xRtcState *s = AM335X_RTC(dev);
    int64_t now = rtc_now(s);

    memset(s->regs, 0, sizeof(s->regs));
    rtc_to_regs(mktimegm(&(struct tm) { .tm_year = 100, .tm_mday = 1 }),
                &s->regs[RTC_ALARM / 4]);
    memcpy(&s->regs[RTC_ALARM2 / 4], &s->regs[RTC_ALARM / 4], 6 * 4);
    s->regs[RTC_OSC / 4] = 0x10;
    /* the clock has its own supply, and runs on through a reset */
    s->regs[RTC_CTRL / 4] = CTRL_RUN;
    rtc_set(s, now);
    rtc_update(s);
}

static const VMStateDescription vmstate_rtc = {
    .name = TYPE_AM335X_RTC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, AM335xRtcState),
        VMSTATE_INT64(base, AM335xRtcState),
        VMSTATE_INT64(base_ns, AM335xRtcState),
        VMSTATE_UINT32_ARRAY(regs, AM335xRtcState, RTC_REGS),
        VMSTATE_END_OF_LIST()
    }
};

static void rtc_realize(DeviceState *dev, Error **errp)
{
    AM335xRtcState *s = AM335X_RTC(dev);
    struct tm tm;

    s->timer = timer_new_ns(rtc_clock, rtc_timer, s);
    qemu_get_timedate(&tm, 0);
    rtc_set(s, mktimegm(&tm));
}

static void rtc_init(Object *obj)
{
    AM335xRtcState *s = AM335X_RTC(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &rtc_ops, s, TYPE_AM335X_RTC,
                          0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    sysbus_init_irq(sbd, &s->alarm_irq);
    qdev_init_gpio_out_named(DEVICE(obj), &s->power_en, "pmic-power-en", 1);
}

static void rtc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x real-time clock";
    dc->realize = rtc_realize;
    dc->vmsd = &vmstate_rtc;
    device_class_set_legacy_reset(dc, rtc_reset);
}

static const TypeInfo am335x_rtc_types[] = {
    {
        .name = TYPE_AM335X_RTC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xRtcState),
        .instance_init = rtc_init,
        .class_init = rtc_class_init,
    },
};

DEFINE_TYPES(am335x_rtc_types)
