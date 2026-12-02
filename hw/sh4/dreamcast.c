/*
 * Sega Dreamcast machine.
 *
 * Device behaviour is based on GXemul 0.7.0's Dreamcast emulation by
 * Anders Gavare, with register definitions from NetBSD and KallistiOS.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "qemu/module.h"
#include "target/sh4/cpu.h"
#include "hw/core/boards.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/sh4/dreamcast.h"
#include "hw/sh4/dreamcast-aica.h"
#include "hw/sh4/dreamcast-internal.h"
#include "hw/sh4/dreamcast-prom.h"
#include "hw/sh4/sh.h"
#include "hw/sh4/sh7750_regs.h"
#include "system/address-spaces.h"
#include "system/block-backend.h"
#include "system/blockdev.h"
#include "system/memory.h"
#include "system/reset.h"
#include "system/runstate.h"

#define DC_BIOS_SIZE        (2 * MiB)
#define DC_FLASH_SIZE       (128 * KiB)
#define DC_RAM_BASE         0x0c000000
#define DC_RAM_SIZE         (16 * MiB)

#define DC_ROMFONT_P2       0x80100020
#define DC_MACHINE_ID_P2    0x80000068

#define TRAPA_REBOOT        17
#define TRAPA_BOOT_CD       16
#define TRAPA_MENU          12

static hwaddr dc_boot_pc;
static bool dc_booting_from_cdrom;

void dc_mem_write(hwaddr addr, const void *buf, size_t len)
{
    address_space_rw(&address_space_memory, addr, MEMTXATTRS_UNSPECIFIED,
                     (void *)buf, len, true);
}

void dc_mem_read(hwaddr addr, void *buf, size_t len)
{
    address_space_rw(&address_space_memory, addr, MEMTXATTRS_UNSPECIFIED,
                     buf, len, false);
}

static void dc_put16(hwaddr addr, uint16_t val)
{
    uint8_t buf[2];

    stw_le_p(buf, val);
    dc_mem_write(addr, buf, sizeof(buf));
}

static void dc_put32(hwaddr addr, uint32_t val)
{
    uint8_t buf[4];

    stl_le_p(buf, val);
    dc_mem_write(addr, buf, sizeof(buf));
}

/* ------------------------------------------------------------------ */
/* PROM shim and machine                                               */
/* ------------------------------------------------------------------ */

static void dreamcast_prom_setup(void)
{
    int i;

    /* Syscall vectors point into a row of TRAPA stubs in main RAM. */
    for (i = 0; i < 0x50; i += 4) {
        dc_put32(DC_RAM_BASE + 0xb0 + i, 0x8c000100 + i);
        dc_put16(DC_RAM_BASE + 0x100 + i, dreamcast_trapa_op(i / 4));
    }

    /* Jump to 0xa0000000 reboots/shuts down the machine. */
    dc_put16(0x00000000, dreamcast_trapa_op(TRAPA_REBOOT));
    dc_put32(DC_RAM_BASE + 0x68, 0);
    dc_put32(DC_MACHINE_ID_P2 & 0x1fffffff, 0);
    dc_put32((DC_MACHINE_ID_P2 & 0x1fffffff) + 4, 0);

    /* A crude ROM font: enough for the glyph-vector syscall to succeed. */
    for (i = 0; i < 288 * 36 / 2; i++) {
        dc_put16((DC_ROMFONT_P2 & 0x1fffffff) + i * 2,
                 (uint16_t)((i * 1103515245u + 12345u) >> 16));
    }
}

/*
 * SH4 privileged mode can bank registers r0-r7.  PROM callers run in that
 * mode, so syscall arguments and results have to use the banked view.
 */
static unsigned int dreamcast_reg_bank(CPUSH4State *env)
{
    uint32_t sr = cpu_read_sr(env);

    return (sr & ((1u << SR_MD) | (1u << SR_RB))) ==
           ((1u << SR_MD) | (1u << SR_RB)) ? 0x10 : 0;
}

static bool dreamcast_prom_trapa(CPUSH4State *env, uint32_t tra)
{
    unsigned int vector = tra & 0xff;
    unsigned int bank = dreamcast_reg_bank(env);
    uint32_t *r0 = &env->gregs[0 ^ bank];
    uint32_t r1 = env->gregs[1 ^ bank];
    uint32_t r6 = env->gregs[6 ^ bank];
    uint32_t r7 = env->gregs[7 ^ bank];

    switch (vector) {
    case 0: /* SYSINFO */
        switch (r7) {
        case 0: /* SYSINFO_INIT */
            break;
        case 3: /* SYSINFO_ID */
            *r0 = DC_MACHINE_ID_P2;
            break;
        default:
            *r0 = 0xffffffffu;
            break;
        }
        break;

    case 1: /* ROMFONT */
        if (r1 != 0) {
            return false;
        }
        *r0 = DC_ROMFONT_P2;
        break;

    case 2: /* FLASHROM */
        *r0 = 0xffffffffu;
        break;

    case 3: /* GDROM emulation */
        if (r6 != 0) {
            return false;
        }
        switch (r7) {
        case 0: /* GDROM_SEND_COMMAND */
            *r0 = 0xffffffffu;
            break;
        case 1: /* GDROM_CHECK_COMMAND */
            *r0 = 0;
            break;
        case 3: /* GDROM_INIT */
            *r0 = 0;
            break;
        case 2: /* GDROM_MAINLOOP */
        case 4: /* GDROM_CHECK_DRIVE */
            /* GXemul leaves r0 alone for these. */
            break;
        default:
            *r0 = 0xffffffffu;
            break;
        }
        break;

    case TRAPA_MENU:
        if (dc_booting_from_cdrom) {
            dc_booting_from_cdrom = false;
            env->pc = 0x8c00b800;
            return true;
        }
        env->pc -= 2;
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        return true;

    case TRAPA_BOOT_CD:
        dc_booting_from_cdrom = true;
        env->pc = 0x8c008300;
        return true;

    case TRAPA_REBOOT:
        env->pc -= 2;
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        return true;

    default:
        return false;
    }

    env->pc = env->pr;
    return true;
}

static void dreamcast_cpu_reset(void *opaque)
{
    SuperHCPU *cpu = opaque;
    CPUSH4State *env = &cpu->env;

    cpu_reset(CPU(cpu));
    env->pc = dc_boot_pc | 0xa0000000;
    cpu_write_sr(env, (1u << SR_MD) | (1u << SR_RB) | (1u << SR_BL) |
                      (0xfu << 4));
    env->pr = 0x8c000130;
    env->vbr = 0;
    env->gbr = 0;
    env->gregs[15] = 0x8c000000 + DC_RAM_SIZE - 4;
}

static void dreamcast_add_ram(MemoryRegion *sysmem, MemoryRegion *region,
                              const char *name, hwaddr addr, uint64_t size)
{
    memory_region_init_ram(region, NULL, name, size, &error_fatal);
    memory_region_add_subregion(sysmem, addr, region);
}

static void dreamcast_init(MachineState *machine)
{
    MemoryRegion *sysmem = get_system_memory();
    MemoryRegion *bootrom, *flash, *ram, *ram_mirror;
    MemoryRegion *g2_modem;
    MemoryRegion *ta_extra;
    DeviceState *pvr;
    DeviceState *aica;
    SuperHCPU *cpu;
    DreamcastAsic *asic;
    struct SH7750State *sh4;
    DriveInfo *dinfo;
    BlockBackend *gdrom_blk = NULL;
    uint8_t ip_bin[32 * 1024];

    cpu = SUPERH_CPU(cpu_create(machine->cpu_type));
    sh4_trapa_hook = dreamcast_prom_trapa;

    bootrom = g_new(MemoryRegion, 1);
    flash = g_new(MemoryRegion, 1);
    ram = g_new(MemoryRegion, 1);
    ram_mirror = g_new(MemoryRegion, 1);
    g2_modem = g_new(MemoryRegion, 1);
    ta_extra = g_new(MemoryRegion, 1);

    dreamcast_add_ram(sysmem, bootrom, "dreamcast.bootrom", 0, DC_BIOS_SIZE);
    dreamcast_add_ram(sysmem, flash, "dreamcast.flash", 0x00200000,
                      DC_FLASH_SIZE);
    dreamcast_add_ram(sysmem, g2_modem, "dreamcast.g2-modem", 0x00600004, 4);
    memory_region_init_ram(ram, NULL, "dreamcast.ram", DC_RAM_SIZE,
                           &error_fatal);
    memory_region_add_subregion(sysmem, DC_RAM_BASE, ram);
    memory_region_init_alias(ram_mirror, NULL, "dreamcast.ram-mirror", ram,
                             0, DC_RAM_SIZE);
    memory_region_add_subregion(sysmem, 0x0e000000, ram_mirror);
    dreamcast_add_ram(sysmem, ta_extra, "dreamcast.ta-extra", 0x10800000,
                      24 * MiB);

    sh4 = sh7750_init(cpu, sysmem);
    /*
     * KOS's cable-select probe relies on port A behaving the way it does on a
     * Dreamcast.  GXemul forces the low two PDTRA bits during the probe and
     * reports VGA on bits 8 and 9; do the same here.
     */
    sh7750_set_dreamcast_quirks(sh4);
    asic = dreamcast_asic_init(sysmem, sh7750_irl(sh4));
    dreamcast_g2_init(sysmem);

    dinfo = drive_get(IF_IDE, 0, 0);
    if (dinfo) {
        gdrom_blk = blk_by_legacy_dinfo(dinfo);
    }
    dreamcast_gdrom_init(sysmem, asic, gdrom_blk);

    pvr = dreamcast_pvr_create(asic, sh4);
    dreamcast_maple_init(sysmem, asic, dreamcast_pvr_console(pvr));
    dreamcast_rtc_init(sysmem);

    aica = qdev_new(TYPE_DREAMCAST_AICA);
    if (machine->audiodev) {
        qdev_prop_set_string(aica, "audiodev", machine->audiodev);
    }
    sysbus_realize(SYS_BUS_DEVICE(aica), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(aica), 0, 0x00700000);
    sysbus_mmio_map(SYS_BUS_DEVICE(aica), 1, 0x00800000);
    sysbus_mmio_map(SYS_BUS_DEVICE(aica), 2, 0x02800000);
    object_unref(OBJECT(aica));

    /*
     * PROM setup runs before any firmware load: a BIOS image is allowed to
     * overwrite the reboot trap at 0xa0000000, as it does under GXemul.
     */
    dreamcast_prom_setup();

    if (machine->firmware) {
        if (load_image_targphys(machine->firmware, 0, DC_BIOS_SIZE, NULL) < 0) {
            error_report("dreamcast: could not load BIOS '%s'",
                         machine->firmware);
            exit(1);
        }
    }

    dc_boot_pc = 0;
    if (machine->kernel_filename) {
        ssize_t size = load_image_targphys(machine->kernel_filename,
                                           DC_RAM_BASE + 0x10000,
                                           DC_RAM_SIZE - 0x10000, NULL);

        if (size < 0) {
            error_report("dreamcast: could not load kernel '%s'",
                         machine->kernel_filename);
            exit(1);
        }
        dc_boot_pc = DC_RAM_BASE + 0x10000;
    } else if (!machine->firmware && gdrom_blk) {
        /* Load the IP.BIN bootstrap from the GD-ROM image. */
        int ret;

        memset(ip_bin, 0, sizeof(ip_bin));
        ret = blk_pread(gdrom_blk, 0, sizeof(ip_bin), ip_bin, 0);
        if (ret < 0) {
            error_report("dreamcast: could not read IP.BIN: %s",
                         strerror(-ret));
        } else {
            dc_mem_write(DC_RAM_BASE + 0x8000, ip_bin, sizeof(ip_bin));
            dc_boot_pc = DC_RAM_BASE + 0x8000;
        }
    }

    qemu_register_reset(dreamcast_cpu_reset, cpu);
}

static void dreamcast_machine_init(MachineClass *mc)
{
    mc->desc = "Sega Dreamcast (SH7750)";
    mc->init = dreamcast_init;
    mc->default_cpu_type = TYPE_SH7750_CPU;
    mc->block_default_type = IF_IDE;
    machine_add_audiodev_property(mc);
}

DEFINE_MACHINE("dreamcast", dreamcast_machine_init)
