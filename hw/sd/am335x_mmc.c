/*
 * TI AM335x MMC/SD controller (MMCHS)
 *
 * A standard SD host controller at offset 0x200, with the system
 * registers of the OMAP in front of it. The same block is in the OMAP3,
 * 0x100 bytes lower. One difference from the standard: a 136-bit response
 * is kept whole, with its checksum.
 * See the AM335x Technical Reference Manual (SPRUH73), chapter 18.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/sd/sdhci.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "sdhci-internal.h"

#define MMC_SIZE            0x1000
#define MMC_SYS             0x100   /* the system registers */
#define MMC_SYS_SIZE        0x100
#define MMC_SDHCI           0x200
#define MMC_SDHCI_SIZE      0x100

#define SYS_SYSCONFIG       0x10
#define SYS_SYSSTATUS       0x14
#define SYS_CSRE            0x24
#define SYS_SYSTEST         0x28
#define SYS_CON             0x2c
#define SYS_PWCNT           0x30

/* 3.0 V, 1.8 V, high speed, DMA, blocks of up to 1024 bytes */
#define MMC_CAPA            0x06e10080

OBJECT_DECLARE_SIMPLE_TYPE(AM335xMmcState, AM335X_MMC)

struct AM335xMmcState {
    SysBusDevice parent_obj;

    MemoryRegion container;
    MemoryRegion sys;
    MemoryRegion rsp;
    SDHCIState sdhci;
    uint32_t regs[MMC_SYS_SIZE / 4];
};

static uint64_t mmc_sys_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xMmcState *s = opaque;

    switch (offset) {
    case SYS_SYSSTATUS:
        return 1;                   /* reset done */
    case SYS_SYSCONFIG:
    case SYS_CSRE:
    case SYS_SYSTEST:
    case SYS_CON:
    case SYS_PWCNT:
        return s->regs[offset / 4];
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void mmc_sys_write(void *opaque, hwaddr offset, uint64_t value,
                          unsigned size)
{
    AM335xMmcState *s = opaque;

    switch (offset) {
    case SYS_SYSCONFIG:
        if (value & 2) {
            memset(s->regs, 0, sizeof(s->regs));
            device_cold_reset(DEVICE(&s->sdhci));
        }
        s->regs[offset / 4] = value & ~2;
        break;
    case SYS_CSRE:
    case SYS_SYSTEST:
    case SYS_CON:
    case SYS_PWCNT:
        s->regs[offset / 4] = value;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
}

static const MemoryRegionOps mmc_sys_ops = {
    .read = mmc_sys_read,
    .write = mmc_sys_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

/* The checksum byte at the end of a 136-bit response. */
static uint8_t mmc_r2_crc(const uint32_t *rspreg)
{
    uint8_t crc = 0;

    for (int i = 119; i >= 0; i--) {
        bool bit = (rspreg[i / 32] >> (i % 32)) & 1;
        bool top = crc & 0x40;

        crc = (crc << 1) & 0x7f;
        if (top != bit) {
            crc ^= 0x09;
        }
    }
    return crc << 1 | 1;
}

static uint64_t mmc_rsp_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xMmcState *s = opaque;
    const uint32_t *rspreg = s->sdhci.rspreg;
    int n = offset / 4;

    if ((s->sdhci.cmdreg & SDHC_CMD_RESPONSE) != 1) {
        return rspreg[n];
    }
    /* the SD host controller dropped the last 8 bits: put them back */
    return rspreg[n] << 8 | (n ? rspreg[n - 1] >> 24 : mmc_r2_crc(rspreg));
}

static void mmc_rsp_write(void *opaque, hwaddr offset, uint64_t value,
                          unsigned size)
{
    /* read only */
}

static const MemoryRegionOps mmc_rsp_ops = {
    .read = mmc_rsp_read,
    .write = mmc_rsp_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void mmc_reset(DeviceState *dev)
{
    AM335xMmcState *s = AM335X_MMC(dev);

    memset(s->regs, 0, sizeof(s->regs));
    device_cold_reset(DEVICE(&s->sdhci));
}

static const VMStateDescription vmstate_mmc = {
    .name = TYPE_AM335X_MMC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, AM335xMmcState, MMC_SYS_SIZE / 4),
        VMSTATE_END_OF_LIST()
    }
};

static void mmc_realize(DeviceState *dev, Error **errp)
{
    AM335xMmcState *s = AM335X_MMC(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
    SysBusDevice *sdhci = SYS_BUS_DEVICE(&s->sdhci);

    object_property_set_uint(OBJECT(&s->sdhci), "sd-spec-version", 2,
                             &error_abort);
    object_property_set_uint(OBJECT(&s->sdhci), "capareg", MMC_CAPA,
                             &error_abort);
    if (!sysbus_realize(sdhci, errp)) {
        return;
    }
    memory_region_add_subregion(&s->container, MMC_SDHCI,
                                sysbus_mmio_get_region(sdhci, 0));
    sysbus_pass_irq(sbd, sdhci);
    object_property_add_alias(OBJECT(dev), "sd-bus", OBJECT(sdhci), "sd-bus");
}

static void mmc_init(Object *obj)
{
    AM335xMmcState *s = AM335X_MMC(obj);

    object_initialize_child(obj, "sdhci", &s->sdhci, TYPE_SYSBUS_SDHCI);
    memory_region_init(&s->container, obj, TYPE_AM335X_MMC, MMC_SIZE);
    memory_region_init_io(&s->sys, obj, &mmc_sys_ops, s, "am335x-mmc.sys",
                          MMC_SYS_SIZE);
    memory_region_add_subregion(&s->container, MMC_SYS, &s->sys);
    memory_region_init_io(&s->rsp, obj, &mmc_rsp_ops, s, "am335x-mmc.rsp",
                          16);
    memory_region_add_subregion_overlap(&s->container,
                                        MMC_SDHCI + SDHC_RSPREG0, &s->rsp, 1);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->container);
}

static void mmc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x MMC/SD controller";
    dc->realize = mmc_realize;
    dc->vmsd = &vmstate_mmc;
    device_class_set_legacy_reset(dc, mmc_reset);
}

static const TypeInfo am335x_mmc_types[] = {
    {
        .name = TYPE_AM335X_MMC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xMmcState),
        .instance_init = mmc_init,
        .class_init = mmc_class_init,
    },
};

DEFINE_TYPES(am335x_mmc_types)
