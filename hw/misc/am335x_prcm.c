/*
 * TI AM335x power, reset and clock management (PRCM) and control module
 *
 * The PRCM keeps what software writes, and answers the questions software
 * waits for: is the module on, is the PLL locked. It gives each timer its
 * clock. The control module holds the pin settings and the chip's fuses.
 * See the AM335x Technical Reference Manual (SPRUH73), chapters 8 and 9.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/core/clock.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/module.h"
#include "system/runstate.h"

#define CLK_OSC_HZ          24000000
#define CLK_32K_HZ          32768

/* -------- PRCM -------- */

#define PRCM_SIZE           0x1400
#define PRCM_REGS           (PRCM_SIZE / 4)

#define CM_PER              0x000
#define CM_WKUP             0x400
#define CM_DPLL             0x500
#define CM_MPU              0x600
#define CM_RTC              0x800
#define CM_GFX              0x900
#define CM_CEFUSE           0xa00
#define PRM_DEVICE          0xf00
#define PRM_RSTCTRL         0xf00
#define PRM_RSTST           0xf08

#define MODULEMODE_ENABLE   2
#define IDLEST_DISABLED     (3 << 16)

OBJECT_DECLARE_SIMPLE_TYPE(AM335xPrcmState, AM335X_PRCM)

struct AM335xPrcmState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    Clock *timer_clk[AM335X_PRCM_NUM_CLKS];
    uint32_t regs[PRCM_REGS];
};

/* CLKSEL register of each timer clock. 0: no choice, always 32 kHz. */
static const uint16_t prcm_clksel[AM335X_PRCM_NUM_CLKS] = {
    0, 0x528, 0x508, 0x50c, 0x510, 0x518, 0x51c, 0x504,
};

/* Is this a module's CLKCTRL register, with MODULEMODE and IDLEST? */
static bool prcm_is_clkctrl(hwaddr offset)
{
    switch (offset) {
    case CM_PER + 0x14 ... CM_PER + 0x118:
    case CM_PER + 0x120 ... CM_PER + 0x128:
    case CM_PER + 0x130 ... CM_PER + 0x13c:
    case CM_WKUP + 0x04 ... CM_WKUP + 0x14:
    case CM_WKUP + 0xb0 ... CM_WKUP + 0xc8:
    case CM_WKUP + 0xd4:
    case CM_MPU + 0x04:
    case CM_RTC + 0x00:
    case CM_GFX + 0x04:
    case CM_CEFUSE + 0x20:
        return true;
    default:
        return false;
    }
}

/* CLKMODE register of a PLL's IDLEST register. 0: not an IDLEST register. */
static hwaddr prcm_pll_clkmode(hwaddr offset)
{
    switch (offset) {
    case CM_WKUP + 0x20:            /* MPU */
        return CM_WKUP + 0x88;
    case CM_WKUP + 0x34:            /* DDR */
        return CM_WKUP + 0x94;
    case CM_WKUP + 0x48:            /* display */
        return CM_WKUP + 0x98;
    case CM_WKUP + 0x5c:            /* core */
        return CM_WKUP + 0x90;
    case CM_WKUP + 0x70:            /* peripherals */
        return CM_WKUP + 0x8c;
    default:
        return 0;
    }
}

static uint32_t prcm_timer_hz(AM335xPrcmState *s, int n)
{
    uint32_t sel = prcm_clksel[n] ? s->regs[prcm_clksel[n] / 4] : 0;

    if (n == 0) {
        return CLK_32K_HZ;
    }
    if (n == 1) {                   /* the 1 ms timer */
        switch (sel & 7) {
        case 0:
            return CLK_OSC_HZ;
        case 2:
            return 0;               /* TCLKIN pin: nothing on it */
        default:
            return CLK_32K_HZ;
        }
    }
    switch (sel & 3) {
    case 1:
        return CLK_OSC_HZ;
    case 2:
        return CLK_32K_HZ;
    default:
        return 0;
    }
}

static void prcm_update_clocks(AM335xPrcmState *s)
{
    for (int n = 0; n < AM335X_PRCM_NUM_CLKS; n++) {
        clock_update_hz(s->timer_clk[n], prcm_timer_hz(s, n));
    }
}

static uint64_t prcm_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xPrcmState *s = opaque;
    uint32_t value = s->regs[offset / 4];
    hwaddr clkmode = prcm_pll_clkmode(offset);

    if (clkmode) {
        /* locked as soon as it is asked to lock, else in bypass */
        return (s->regs[clkmode / 4] & 7) == 7 ? 0x001 : 0x100;
    }
    if (prcm_is_clkctrl(offset)) {
        value &= ~IDLEST_DISABLED;
        if ((value & 3) != MODULEMODE_ENABLE) {
            value |= IDLEST_DISABLED;
        }
    }
    return value;
}

static void prcm_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    AM335xPrcmState *s = opaque;

    switch (offset) {
    case PRM_RSTCTRL:
        if (value & 3) {
            s->regs[PRM_RSTST / 4] |= value & 1 ? 2 : 1;
            qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        }
        break;
    case PRM_RSTST:
        s->regs[offset / 4] &= ~value;
        break;
    default:
        s->regs[offset / 4] = value;
        if (offset >= CM_DPLL && offset < CM_MPU) {
            prcm_update_clocks(s);
        }
        break;
    }
}

static const MemoryRegionOps prcm_ops = {
    .read = prcm_read,
    .write = prcm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void prcm_reset(DeviceState *dev)
{
    AM335xPrcmState *s = AM335X_PRCM(dev);
    uint32_t rstst = s->regs[PRM_RSTST / 4];
    /*
     * The PLLs as U-Boot leaves them on a BeagleBone Black. All have
     * N = 23, which makes 1 MHz of the 24 MHz.
     */
    static const struct {
        uint16_t offset;
        uint32_t value;
    } pll[] = {
        { 0x488, 7 }, { 0x42c, 1000 << 8 | 23 }, { 0x4a8, 1 },  /* MPU */
        { 0x494, 7 }, { 0x440, 400 << 8 | 23 }, { 0x4a0, 1 },   /* DDR */
        { 0x490, 7 }, { 0x468, 1000 << 8 | 23 },                /* core */
        { 0x480, 10 }, { 0x484, 8 }, { 0x4d8, 4 },
        { 0x48c, 7 }, { 0x49c, 960 << 8 | 23 }, { 0x4ac, 5 },   /* periph. */
        { 0x498, 4 }, { 0x4a4, 1 },                     /* display: bypass */
    };

    memset(s->regs, 0, sizeof(s->regs));
    s->regs[PRM_RSTST / 4] = rstst ? rstst : 1;
    for (int i = 0; i < ARRAY_SIZE(pll); i++) {
        s->regs[pll[i].offset / 4] = pll[i].value;
    }
    for (hwaddr offset = 0; offset < PRCM_SIZE; offset += 4) {
        if (prcm_is_clkctrl(offset)) {
            s->regs[offset / 4] = MODULEMODE_ENABLE;
        }
    }
    for (int n = 2; n < AM335X_PRCM_NUM_CLKS; n++) {
        s->regs[prcm_clksel[n] / 4] = 1;
    }
    prcm_update_clocks(s);
}

static const VMStateDescription vmstate_prcm = {
    .name = TYPE_AM335X_PRCM,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, AM335xPrcmState, PRCM_REGS),
        VMSTATE_ARRAY_CLOCK(timer_clk, AM335xPrcmState, AM335X_PRCM_NUM_CLKS),
        VMSTATE_END_OF_LIST()
    }
};

static void prcm_init(Object *obj)
{
    AM335xPrcmState *s = AM335X_PRCM(obj);

    memory_region_init_io(&s->iomem, obj, &prcm_ops, s, TYPE_AM335X_PRCM,
                          PRCM_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    for (int n = 0; n < AM335X_PRCM_NUM_CLKS; n++) {
        g_autofree char *name = g_strdup_printf("timer%d-clk", n);

        s->timer_clk[n] = qdev_init_clock_out(DEVICE(obj), name);
    }
}

static void prcm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x power, reset and clock management";
    dc->vmsd = &vmstate_prcm;
    device_class_set_legacy_reset(dc, prcm_reset);
}

/* -------- Control module -------- */

#define SCM_SIZE            0x2000
#define SCM_REGS            (SCM_SIZE / 4)

#define SCM_STATUS          0x040
#define SCM_DEVICE_ID       0x600
#define SCM_MAC_ID0_LO      0x630
#define SCM_MAC_ID0_HI      0x634
#define SCM_MAC_ID1_LO      0x638
#define SCM_MAC_ID1_HI      0x63c

OBJECT_DECLARE_SIMPLE_TYPE(AM335xScmState, AM335X_SCM)

struct AM335xScmState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MACAddr mac;
    uint32_t regs[SCM_REGS];
};

void am335x_scm_set_mac(DeviceState *dev, const MACAddr *mac)
{
    AM335X_SCM(dev)->mac = *mac;
}

static uint64_t scm_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xScmState *s = opaque;
    const uint8_t *a = s->mac.a;

    switch (offset) {
    case SCM_STATUS:
        return 1 << 22;             /* the crystal has 24 MHz */
    case SCM_DEVICE_ID:
        return 0x2b94402e;          /* AM335x silicon revision 2.1 */
    case SCM_MAC_ID0_HI:
        return ldl_le_p(a);
    case SCM_MAC_ID0_LO:
        return lduw_le_p(a + 4);
    case SCM_MAC_ID1_HI:
        return ldl_le_p(a);
    case SCM_MAC_ID1_LO:
        return lduw_le_p(a + 4) ^ 0x8000;
    default:
        return s->regs[offset / 4];
    }
}

static void scm_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    AM335xScmState *s = opaque;

    s->regs[offset / 4] = value;
}

static const MemoryRegionOps scm_ops = {
    .read = scm_read,
    .write = scm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void scm_reset(DeviceState *dev)
{
    AM335xScmState *s = AM335X_SCM(dev);

    memset(s->regs, 0, sizeof(s->regs));
}

static const VMStateDescription vmstate_scm = {
    .name = TYPE_AM335X_SCM,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, AM335xScmState, SCM_REGS),
        VMSTATE_END_OF_LIST()
    }
};

static void scm_init(Object *obj)
{
    AM335xScmState *s = AM335X_SCM(obj);

    memory_region_init_io(&s->iomem, obj, &scm_ops, s, TYPE_AM335X_SCM,
                          SCM_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static void scm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x control module";
    dc->vmsd = &vmstate_scm;
    device_class_set_legacy_reset(dc, scm_reset);
}

static const TypeInfo am335x_prcm_types[] = {
    {
        .name = TYPE_AM335X_PRCM,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xPrcmState),
        .instance_init = prcm_init,
        .class_init = prcm_class_init,
    },
    {
        .name = TYPE_AM335X_SCM,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xScmState),
        .instance_init = scm_init,
        .class_init = scm_class_init,
    },
};

DEFINE_TYPES(am335x_prcm_types)
