/*
 * BeagleBone Black
 *
 * A TI AM3358 with 512 MB of memory, an SD card slot, Ethernet and a
 * serial console on UART 0. On I2C bus 0 are the board's EEPROM, the power
 * management chip and the HDMI transmitter. The 2 or 4 GB of eMMC on the
 * board is not there.
 *
 * There is no boot ROM: -kernel starts a Linux zImage (with -dtb) or an
 * ELF file.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/arm/boot.h"
#include "hw/core/boards.h"
#include "hw/core/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "hw/nvram/eeprom_at24c.h"
#include "hw/sd/sd.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "system/address-spaces.h"
#include "system/block-backend.h"
#include "system/blockdev.h"

#define TYPE_BEAGLEBONE_MACHINE MACHINE_TYPE_NAME("beaglebone-black")
OBJECT_DECLARE_SIMPLE_TYPE(BeagleBoneMachineState, BEAGLEBONE_MACHINE)

struct BeagleBoneMachineState {
    MachineState parent;

    AM335xState soc;
    struct arm_boot_info bootinfo;
};

/* What the board says about itself: magic number, name, version, serial. */
static const uint8_t beaglebone_eeprom[] =
    "\xaa\x55\x33\xee" "A335BNLT" "000C" "0000BBBK0000";

static void beaglebone_init(MachineState *machine)
{
    BeagleBoneMachineState *s = BEAGLEBONE_MACHINE(machine);
    DriveInfo *di = drive_get(IF_SD, 0, 0);
    DeviceState *card, *pmic;
    I2CBus *i2c0;

    if (machine->firmware) {
        error_report("This machine has no firmware: use -kernel");
        exit(1);
    }
    if (machine->ram_size > 1 * GiB) {
        error_report("This machine has at most 1 GB of memory");
        exit(1);
    }
    memory_region_add_subregion(get_system_memory(), AM335X_SDRAM_BASE,
                                machine->ram);

    object_initialize_child(OBJECT(machine), "soc", &s->soc, TYPE_AM335X);
    qdev_realize(DEVICE(&s->soc), NULL, &error_fatal);

    i2c0 = I2C_BUS(qdev_get_child_bus(s->soc.i2c[0], "i2c"));
    at24c_eeprom_init_rom(i2c0, 0x50, 32 * KiB, beaglebone_eeprom,
                          sizeof(beaglebone_eeprom) - 1);
    pmic = DEVICE(i2c_slave_create_simple(i2c0, TYPE_TPS65217, 0x24));
    qdev_connect_gpio_out(pmic, 0,
                          qdev_get_gpio_in(s->soc.intc, AM335X_IRQ_NMI));
    qdev_connect_gpio_out_named(s->soc.rtc, "pmic-power-en", 0,
                                qdev_get_gpio_in_named(pmic, "pwr-en", 0));
    i2c_slave_create_simple(i2c0, TYPE_TDA19988, 0x70);
    i2c_slave_create_simple(i2c0, TYPE_TDA19988_CEC, 0x34);

    card = qdev_new(TYPE_SD_CARD);
    if (di) {
        qdev_prop_set_drive_err(card, "drive", blk_by_legacy_dinfo(di),
                                &error_fatal);
    }
    qdev_realize_and_unref(card,
                           qdev_get_child_bus(DEVICE(&s->soc), "sd-bus"),
                           &error_fatal);

    s->bootinfo.loader_start = AM335X_SDRAM_BASE;
    s->bootinfo.ram_size = machine->ram_size;
    s->bootinfo.board_id = 3589;    /* beaglebone */
    arm_load_kernel(&s->soc.cpu, machine, &s->bootinfo);
}

static void beaglebone_machine_class_init(ObjectClass *klass,
                                          const void *data)
{
    MachineClass *mc = MACHINE_CLASS(klass);
    static const char * const valid_cpu_types[] = {
        ARM_CPU_TYPE_NAME("cortex-a8"),
        NULL
    };

    mc->desc = "BeagleBone Black (Cortex-A8)";
    mc->init = beaglebone_init;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a8");
    mc->valid_cpu_types = valid_cpu_types;
    mc->block_default_type = IF_SD;
    mc->default_ram_size = 512 * MiB;
    mc->default_ram_id = "beaglebone.ram";
    mc->auto_create_sdcard = true;
    mc->no_floppy = true;
    mc->no_cdrom = true;
    mc->no_parallel = true;
}

static const TypeInfo beaglebone_types[] = {
    {
        .name = TYPE_BEAGLEBONE_MACHINE,
        .parent = TYPE_MACHINE,
        .class_init = beaglebone_machine_class_init,
        .instance_size = sizeof(BeagleBoneMachineState),
    },
};

DEFINE_TYPES(beaglebone_types)
