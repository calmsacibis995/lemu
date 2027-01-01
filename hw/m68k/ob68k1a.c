/*
 * Omnibyte OB68K1A
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A Multibus computer board of 1982 with a 68000, two serial ports and a
 * 6840 timer.  Whitesmiths sold Idris/S68K for it, with an OB68K230 board
 * (two 68230, one for the disks and one for a calendar clock) and an SMS5001
 * controller for Winchester disks and 8-inch floppies.
 *
 * Address map:
 *
 *   000000  RAM; the Idris boot ROM needs 128 KB
 *   fe0000  MACSbug ROM
 *   fe4000  Idris boot ROM
 *   ff8000  OB68K230: the disks' 68230 at even addresses, the clock's at
 *           odd ones
 *   ffff01  6850, the console; ffff21 the second port
 *   ffff61  6840, at odd addresses
 *
 * What is not there gives a bus error: the kernel finds the end of the RAM
 * that way.
 *
 * Interrupts, autovectored: 4 the 6840, 5 and 6 the 6850s.
 *
 * References: OB68K1A User's Manual; the sources in Idris/S68K 2.1.
 */

#include "qemu/osdep.h"
#include "qemu/cutils.h"
#include "qemu/datadir.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "exec/cputlb.h"
#include "exec/page-protection.h"
#include "exec/target_page.h"
#include "hw/block/sms5001.h"
#include "hw/char/mc6850.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/misc/mc68230.h"
#include "hw/timer/mc6840.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/block-backend.h"
#include "system/blockdev.h"
#include "system/qtest.h"
#include "system/reset.h"
#include "system/rtc.h"
#include "system/system.h"
#include "target/m68k/cpu.h"

#define RAM_MAX             (8 * MiB)
#define ROM_BASE            0xfe0000
#define ROM_SIZE            (32 * KiB)
#define ROM_IDRIS           0x4000
#define PIT_BASE            0xff8000
#define ACIA_BASE           0xffff00
#define ACIA_STEP           0x20
#define PTM_BASE            0xffff60
#define PORTS               2

#define ACIA_8N1            0x15    /* clock / 16, no interrupts */

#define LEVEL_TIMER         4
#define LEVEL_ACIA          5

/* The outputs of port C to the MSM5832 clock; all are active when low */
#define CLOCK_HOLD          0x04
#define CLOCK_READ          0x02
#define CLOCK_WRITE         0x01

#define CLOCK_DIGITS        13

#define TYPE_OB68K1A_MACHINE MACHINE_TYPE_NAME("ob68k1a")
OBJECT_DECLARE_SIMPLE_TYPE(OB68K1AState, OB68K1A_MACHINE)

typedef struct OB68K1AACIA {
    MemoryRegion mmio;
    MC6850State *chip;
} OB68K1AACIA;

struct OB68K1AState {
    MachineState parent_obj;

    M68kCPU *cpu;
    MemoryRegion rom, pit_io;
    bool monitor;               /* the ROM has the reset vector */
    MC68230State *disk_pit, *clock_pit;
    OB68K1AACIA acia[PORTS];
    uint8_t levels;             /* the interrupts that are up */

    uint8_t clock_control, clock_bus;
    uint8_t digit[CLOCK_DIGITS];
    bool clock_written;
    int64_t clock_offset;       /* seconds from the host's time */
};

static bool ob68k1a_translate(void *opaque, vaddr va, MMUAccessType type,
                              bool super, bool debug, hwaddr *phys, int *prot,
                              int *lg_page_size)
{
    /* no MMU, but the top byte of an address is not on the bus */
    *phys = va & 0xffffff;
    *prot = PAGE_READ | PAGE_WRITE | PAGE_EXEC;
    *lg_page_size = TARGET_PAGE_BITS;
    return true;
}

static void ob68k1a_set_irq(void *opaque, int n, int level)
{
    OB68K1AState *s = opaque;
    int top;

    s->levels = deposit32(s->levels, n, 1, !!level);
    top = s->levels ? 31 - clz32(s->levels) : 0;
    m68k_set_irq_level(s->cpu, top, EXCP_SPURIOUS + top);
}

/* -------- the calendar clock, an MSM5832 -------- */

/* Seconds, minutes, hours: two digits each; day of the week; day, month, year */
static void ob68k1a_clock_latch(OB68K1AState *s)
{
    struct tm tm;
    uint8_t *d = s->digit;

    qemu_get_timedate(&tm, s->clock_offset);
    d[0] = tm.tm_sec % 10;
    d[1] = tm.tm_sec / 10;
    d[2] = tm.tm_min % 10;
    d[3] = tm.tm_min / 10;
    d[4] = tm.tm_hour % 10;
    d[5] = tm.tm_hour / 10 | 8;         /* 24 hours */
    d[6] = tm.tm_wday;
    d[7] = tm.tm_mday % 10;
    d[8] = tm.tm_mday / 10;
    d[9] = (tm.tm_mon + 1) % 10;
    d[10] = (tm.tm_mon + 1) / 10;
    d[11] = tm.tm_year % 10;
    d[12] = tm.tm_year / 10 % 10;
}

static void ob68k1a_clock_set(OB68K1AState *s)
{
    uint8_t *d = s->digit;
    int year = d[11] + 10 * d[12];
    struct tm tm = {
        .tm_sec = d[0] + 10 * (d[1] & 7),
        .tm_min = d[2] + 10 * (d[3] & 7),
        .tm_hour = d[4] + 10 * (d[5] & 3),
        .tm_mday = d[7] + 10 * (d[8] & 3),
        .tm_mon = d[9] + 10 * (d[10] & 1) - 1,
        .tm_year = year < 70 ? year + 100 : year,
    };

    if (tm.tm_mday && tm.tm_mon >= 0 && tm.tm_mon < 12) {
        s->clock_offset = qemu_timedate_diff(&tm);
    }
}

static uint8_t ob68k1a_clock_pins(void *opaque, int port)
{
    OB68K1AState *s = opaque;
    int n = s->clock_bus >> 4;

    if (port == MC68230_PORT_B && !(s->clock_control & CLOCK_READ) &&
        n < CLOCK_DIGITS) {
        return 0xf0 | s->digit[n];
    }
    return 0xff;
}

static void ob68k1a_clock_drive(void *opaque, int port, uint8_t levels)
{
    OB68K1AState *s = opaque;
    uint8_t old = s->clock_control;

    if (port == MC68230_PORT_B) {
        s->clock_bus = levels;
        return;
    }
    if (port != MC68230_PORT_C) {
        return;
    }
    s->clock_control = levels;
    if (!(levels & CLOCK_HOLD)) {
        int n = s->clock_bus >> 4;

        if (old & CLOCK_HOLD) {
            ob68k1a_clock_latch(s);
            s->clock_written = false;
        }
        if (!(old & CLOCK_WRITE) && (levels & CLOCK_WRITE) &&
            n < CLOCK_DIGITS) {
            s->digit[n] = s->clock_bus & 0x0f;
            s->clock_written = true;
        }
    } else if (!(old & CLOCK_HOLD) && s->clock_written) {
        ob68k1a_clock_set(s);
        s->clock_written = false;
    }
}

static const MC68230Ops ob68k1a_clock_ops = {
    .pins = ob68k1a_clock_pins,
    .drive = ob68k1a_clock_drive,
};

/* -------- the I/O -------- */

static uint64_t ob68k1a_pit_read(void *opaque, hwaddr addr, unsigned size)
{
    OB68K1AState *s = opaque;

    return mc68230_read(addr & 1 ? s->clock_pit : s->disk_pit, addr >> 1);
}

static void ob68k1a_pit_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned size)
{
    OB68K1AState *s = opaque;

    mc68230_write(addr & 1 ? s->clock_pit : s->disk_pit, addr >> 1, val);
}

static const MemoryRegionOps ob68k1a_pit_ops = {
    .read = ob68k1a_pit_read,
    .write = ob68k1a_pit_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static uint64_t ob68k1a_acia_read(void *opaque, hwaddr addr, unsigned size)
{
    return addr & 1 ? mc6850_read(opaque, addr >> 1) : 0xff;
}

static void ob68k1a_acia_write(void *opaque, hwaddr addr, uint64_t val,
                               unsigned size)
{
    if (addr & 1) {
        mc6850_write(opaque, addr >> 1, val);
    }
}

static const MemoryRegionOps ob68k1a_acia_ops = {
    .read = ob68k1a_acia_read,
    .write = ob68k1a_acia_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

/* -------- the machine -------- */

static void ob68k1a_reset(MachineState *machine, ResetType type)
{
    OB68K1AState *s = OB68K1A_MACHINE(machine);
    uint8_t *rom = memory_region_get_ram_ptr(&s->rom);

    s->clock_control = s->clock_bus = 0xff;
    s->clock_written = false;
    qemu_devices_reset(type);
    cpu_reset(CPU(s->cpu));
    if (s->monitor) {
        s->cpu->env.aregs[7] = ldl_be_p(rom);
        s->cpu->env.pc = ldl_be_p(rom + 4);
    } else {
        /* as after "G FE4000" in MACSbug, which has set up the ports */
        for (int i = 0; i < PORTS; i++) {
            mc6850_write(s->acia[i].chip, 0, ACIA_8N1);
        }
        s->cpu->env.aregs[7] = 0x1e000;
        s->cpu->env.pc = ROM_BASE + ROM_IDRIS;
    }
}

static void ob68k1a_load_rom(OB68K1AState *s, const char *name)
{
    g_autofree char *path = qemu_find_file(QEMU_FILE_TYPE_BIOS, name);
    int64_t size = path ? get_image_size(path, NULL) : -1;
    uint8_t *rom;

    memory_region_init_rom(&s->rom, NULL, "ob68k1a.rom", ROM_SIZE,
                           &error_fatal);
    memory_region_add_subregion(get_system_memory(), ROM_BASE, &s->rom);
    rom = memory_region_get_ram_ptr(&s->rom);
    memset(rom, 0xff, ROM_SIZE);
    s->monitor = size == ROM_SIZE;
    if (size > 0 && size <= ROM_SIZE - ROM_IDRIS) {
        load_image_size(path, rom + ROM_IDRIS, ROM_SIZE - ROM_IDRIS);
    } else if (s->monitor) {
        load_image_size(path, rom, ROM_SIZE);
    } else if (!qtest_enabled()) {
        error_report("ob68k1a: cannot load the ROM %s: the Idris boot ROM "
                     "has up to 16 KB (the file cbootob of the boot floppy), "
                     "with MACSbug it is 32 KB", name);
        exit(1);
    }
}

static void ob68k1a_attach(DeviceState *dev, const char *prop,
                           BlockInterfaceType type, int unit)
{
    DriveInfo *dinfo = drive_get(type, 0, unit);

    if (dinfo) {
        qdev_prop_set_drive_err(dev, prop, blk_by_legacy_dinfo(dinfo),
                                &error_fatal);
    }
}

static MC68230State *ob68k1a_add_pit(const MC68230Ops *ops, void *opaque)
{
    DeviceState *dev = qdev_new(TYPE_MC68230);

    mc68230_connect(MC68230(dev), ops, opaque);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    return MC68230(dev);
}

static void ob68k1a_init(MachineState *machine)
{
    OB68K1AState *s = OB68K1A_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();
    SysBusDevice *sbd;
    DeviceState *dev;

    if (machine->ram_size < 128 * KiB || machine->ram_size > RAM_MAX ||
        machine->ram_size % (64 * KiB)) {
        error_report("ob68k1a: the memory is 128 KB to 8 MB, in steps of "
                     "64 KB");
        exit(1);
    }

    s->cpu = M68K_CPU(cpu_create(machine->cpu_type));
    m68k_cpu_set_board_mmu(s->cpu, ob68k1a_translate, s);
    memory_region_add_subregion(sysmem, 0, machine->ram);
    ob68k1a_load_rom(s, machine->firmware ?: "ob68k1a-cboot.rom");

    dev = qdev_new(TYPE_SMS5001);
    ob68k1a_attach(dev, "hd0", IF_IDE, 0);
    ob68k1a_attach(dev, "hd1", IF_IDE, 1);
    ob68k1a_attach(dev, "fd0", IF_FLOPPY, 0);
    ob68k1a_attach(dev, "fd1", IF_FLOPPY, 1);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);

    s->disk_pit = ob68k1a_add_pit(&sms5001_ops, SMS5001(dev));
    s->clock_pit = ob68k1a_add_pit(&ob68k1a_clock_ops, s);
    memory_region_init_io(&s->pit_io, OBJECT(s), &ob68k1a_pit_ops, s,
                          "ob68k230", 0x40);
    memory_region_add_subregion(sysmem, PIT_BASE, &s->pit_io);

    for (int i = 0; i < PORTS; i++) {
        OB68K1AACIA *acia = &s->acia[i];

        dev = qdev_new(TYPE_MC6850);
        acia->chip = MC6850(dev);
        qdev_prop_set_chr(dev, "chardev", serial_hd(i));
        sbd = SYS_BUS_DEVICE(dev);
        sysbus_realize_and_unref(sbd, &error_fatal);
        sysbus_connect_irq(sbd, 0, qemu_allocate_irq(ob68k1a_set_irq, s,
                                                     LEVEL_ACIA + i));
        memory_region_init_io(&acia->mmio, OBJECT(s), &ob68k1a_acia_ops,
                              acia->chip, "ob68k1a.acia", 4);
        memory_region_add_subregion(sysmem, ACIA_BASE + i * ACIA_STEP,
                                    &acia->mmio);
    }

    dev = qdev_new(TYPE_MC6840);
    qdev_prop_set_uint32(dev, "clock-hz", 1000000);
    sbd = SYS_BUS_DEVICE(dev);
    sysbus_realize_and_unref(sbd, &error_fatal);
    sysbus_connect_irq(sbd, 0, qemu_allocate_irq(ob68k1a_set_irq, s,
                                                 LEVEL_TIMER));
    sysbus_mmio_map(sbd, 0, PTM_BASE);
}

static const VMStateDescription vmstate_ob68k1a = {
    .name = "ob68k1a",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(levels, OB68K1AState),
        VMSTATE_UINT8(clock_control, OB68K1AState),
        VMSTATE_UINT8(clock_bus, OB68K1AState),
        VMSTATE_UINT8_ARRAY(digit, OB68K1AState, CLOCK_DIGITS),
        VMSTATE_BOOL(clock_written, OB68K1AState),
        VMSTATE_INT64(clock_offset, OB68K1AState),
        VMSTATE_END_OF_LIST()
    }
};

static void ob68k1a_machine_init(MachineState *machine)
{
    ob68k1a_init(machine);
    vmstate_register(NULL, 0, &vmstate_ob68k1a, OB68K1A_MACHINE(machine));
}

static void ob68k1a_class_init(ObjectClass *oc, const void *data)
{
    static const char * const valid_cpu_types[] = {
        M68K_CPU_TYPE_NAME("m68000"),
        NULL
    };
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Omnibyte OB68K1A";
    mc->init = ob68k1a_machine_init;
    mc->reset = ob68k1a_reset;
    mc->default_cpu_type = M68K_CPU_TYPE_NAME("m68000");
    mc->valid_cpu_types = valid_cpu_types;
    mc->default_ram_size = 512 * KiB;
    mc->default_ram_id = "ob68k1a.ram";
    mc->max_cpus = 1;
    mc->block_default_type = IF_IDE;
    mc->no_cdrom = 1;
    mc->no_parallel = 1;
}

static const TypeInfo ob68k1a_types[] = {
    {
        .name = TYPE_OB68K1A_MACHINE,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(OB68K1AState),
        .class_init = ob68k1a_class_init,
    },
};

DEFINE_TYPES(ob68k1a_types)
