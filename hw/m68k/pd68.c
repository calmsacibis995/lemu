/*
 * PD68 Monoboard
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A Norwegian VMEbus computer board of the middle of the 1980s with a 68000,
 * two serial ports, a floppy controller and a SASI port.  It runs Whitesmiths
 * Idris 3.11.
 *
 * Address map:
 *
 *   000000  RAM
 *   400000  RAM disk, up to 8 MB on VMEbus boards
 *   f00000  EPROM, 32 KB: the monitor SNACKSbug 2.1
 *   f878c0  output latch (16 bits), for the floppy drives
 *   f87901  WD2797 floppy controller, odd addresses
 *   f87941  SCN2661, the second serial port
 *   f87981  SCN2661, the console
 *   f879c1  68230: the SASI port and the clock tick
 *   ff0000  VMEbus short I/O: nothing
 *
 * What is not there gives a bus error: the EPROM and the kernel find the end
 * of the RAM that way.  The RAM disk must not be next to the RAM, or the
 * kernel takes it for more of it.
 *
 * Interrupts, autovectored: 1 the SASI port, 2 and 3 the serial ports, 4 the
 * timer.
 *
 * References: the circuit diagrams; the kernel sources on the computer's own
 * disk.
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/datadir.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "exec/cputlb.h"
#include "exec/page-protection.h"
#include "exec/target_page.h"
#include "hw/block/wd1002shd.h"
#include "hw/block/wd1772.h"
#include "hw/char/scn2661.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/misc/mc68230.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/block-backend.h"
#include "system/blockdev.h"
#include "system/qtest.h"
#include "system/reset.h"
#include "system/system.h"
#include "target/m68k/cpu.h"

#define RAM_DISK_BASE       0x400000
#define RAM_DISK_SIZE       (8 * MiB)
#define RAM_MAX             (RAM_DISK_BASE - 512 * KiB)
#define ROM_BASE            0xf00000
#define ROM_SIZE            (32 * KiB)
#define LATCH_BASE          0xf878c0
#define FDC_BASE            0xf87900
#define EPCI_BASE           0xf87980    /* the console; the other is below */
#define EPCI_STEP           0x40
#define PIT_BASE            0xf879c0
#define PORTS               2

#define LEVEL_SASI          1
#define LEVEL_CONSOLE       3
#define LEVEL_TIMER         4

/* Port A of the 68230, above the lines from the SASI controller */
#define SASI_ACK            0x20
#define SASI_RST            0x40
#define SASI_SEL            0x80

#define LATCH_DRIVE0        0x01
#define LATCH_DRIVE1        0x02
#define LATCH_MOTOR         0x40

#define TYPE_PD68_MACHINE MACHINE_TYPE_NAME("pd68")
OBJECT_DECLARE_SIMPLE_TYPE(PD68State, PD68_MACHINE)

typedef struct PD68Port {
    MemoryRegion mmio;
    SCN2661State *chip;
} PD68Port;

struct PD68State {
    MachineState parent_obj;

    M68kCPU *cpu;
    MemoryRegion rom, ram_disk, latch_io, fdc_io, pit_io;
    MC68230State *pit;
    WD1002SHDState *sasi;
    WD1772State *fdc;
    PD68Port port[PORTS];
    bool has_kernel;
    uint32_t kernel_stack, kernel_entry;

    uint8_t levels;             /* the interrupts that are up */
    uint16_t latch;
};

static bool pd68_translate(void *opaque, vaddr va, MMUAccessType type,
                           bool super, bool debug, hwaddr *phys, int *prot,
                           int *lg_page_size)
{
    /* no MMU, but the top byte of an address is not on the bus */
    *phys = va & 0xffffff;
    *prot = PAGE_READ | PAGE_WRITE | PAGE_EXEC;
    *lg_page_size = TARGET_PAGE_BITS;
    return true;
}

static void pd68_set_irq(void *opaque, int n, int level)
{
    PD68State *s = opaque;
    int top;

    s->levels = deposit32(s->levels, n, 1, !!level);
    top = s->levels ? 31 - clz32(s->levels) : 0;
    m68k_set_irq_level(s->cpu, top, EXCP_SPURIOUS + top);
}

/* -------- the SASI port -------- */

static uint8_t pd68_sasi_pins(void *opaque, int port)
{
    PD68State *s = opaque;

    switch (port) {
    case MC68230_PORT_A:
        return wd1002shd_lines(s->sasi);
    case MC68230_PORT_B:
        return wd1002shd_data(s->sasi);
    default:
        return 0xff;
    }
}

static void pd68_sasi_drive(void *opaque, int port, uint8_t levels)
{
    PD68State *s = opaque;

    if (port == MC68230_PORT_A) {
        wd1002shd_drive(s->sasi, levels & SASI_RST, levels & SASI_SEL,
                        levels & SASI_ACK);
    } else if (port == MC68230_PORT_B) {
        wd1002shd_drive_data(s->sasi, levels);
    }
}

static const MC68230Ops pd68_sasi_ops = {
    .pins = pd68_sasi_pins,
    .drive = pd68_sasi_drive,
};

static void pd68_sasi_req(void *opaque, int n, int level)
{
    PD68State *s = opaque;

    mc68230_set_h2(s->pit, level);
}

/* -------- the I/O, 8-bit chips at the odd addresses -------- */

static uint64_t pd68_pit_read(void *opaque, hwaddr addr, unsigned size)
{
    PD68State *s = opaque;

    return addr & 1 ? mc68230_read(s->pit, addr >> 1) : 0xff;
}

static void pd68_pit_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    PD68State *s = opaque;

    if (addr & 1) {
        mc68230_write(s->pit, addr >> 1, val);
    }
}

static const MemoryRegionOps pd68_pit_ops = {
    .read = pd68_pit_read,
    .write = pd68_pit_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static uint64_t pd68_port_read(void *opaque, hwaddr addr, unsigned size)
{
    return addr & 1 ? scn2661_read(opaque, addr >> 1) : 0xff;
}

static void pd68_port_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    if (addr & 1) {
        scn2661_write(opaque, addr >> 1, val);
    }
}

static const MemoryRegionOps pd68_port_ops = {
    .read = pd68_port_read,
    .write = pd68_port_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static uint64_t pd68_fdc_read(void *opaque, hwaddr addr, unsigned size)
{
    PD68State *s = opaque;

    return addr & 1 ? wd1772_read(s->fdc, addr >> 1) : 0xff;
}

static void pd68_fdc_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    PD68State *s = opaque;

    if (addr & 1) {
        wd1772_write(s->fdc, addr >> 1, val);
    }
}

static const MemoryRegionOps pd68_fdc_ops = {
    .read = pd68_fdc_read,
    .write = pd68_fdc_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static void pd68_set_latch(PD68State *s, uint16_t val)
{
    s->latch = val;
    /* drive 3 is not connected: what reads from no drive gets nothing */
    wd1772_select(s->fdc, val & LATCH_DRIVE0 ? 0 : val & LATCH_DRIVE1 ? 1 : 3,
                  s->fdc->side, val & LATCH_MOTOR);
}

static uint64_t pd68_latch_read(void *opaque, hwaddr addr, unsigned size)
{
    return 0xffff;              /* write only */
}

static void pd68_latch_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    pd68_set_latch(opaque, val);
}

static const MemoryRegionOps pd68_latch_ops = {
    .read = pd68_latch_read,
    .write = pd68_latch_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = {
        .min_access_size = 2,
        .max_access_size = 2,
    },
};

/* -------- the machine -------- */

static void pd68_reset(MachineState *machine, ResetType type)
{
    PD68State *s = PD68_MACHINE(machine);
    uint8_t *rom = memory_region_get_ram_ptr(&s->rom);

    qemu_devices_reset(type);
    pd68_set_latch(s, 0);
    cpu_reset(CPU(s->cpu));
    if (s->has_kernel) {
        s->cpu->env.aregs[7] = s->kernel_stack;
        s->cpu->env.pc = s->kernel_entry;
    } else {
        s->cpu->env.aregs[7] = ldl_be_p(rom);
        s->cpu->env.pc = ldl_be_p(rom + 4);
    }
}

static void pd68_load_rom(PD68State *s, const char *name)
{
    g_autofree char *path = qemu_find_file(QEMU_FILE_TYPE_BIOS, name);
    uint8_t *rom;

    memory_region_init_rom(&s->rom, NULL, "pd68.rom", ROM_SIZE, &error_fatal);
    memory_region_add_subregion(get_system_memory(), ROM_BASE, &s->rom);
    rom = memory_region_get_ram_ptr(&s->rom);
    if (path && load_image_size(path, rom, ROM_SIZE) == ROM_SIZE) {
        return;
    }
    if (!s->has_kernel && !qtest_enabled()) {
        error_report("pd68: cannot load the EPROM %s, 32 KB; without it, "
                     "give a kernel with -kernel", name);
        exit(1);
    }
}

/*
 * -kernel: a Whitesmiths object file, linked for its address.  The header
 * has 28 bytes, in the byte order of the 68000: a magic number, then the
 * sizes of text, data, bss and heap and the addresses of text and data as
 * long words.  A kernel starts with its stack and its entry.
 */
#define OBJECT_MAGIC        0x99
#define OBJECT_HEADER       28

static void pd68_load_kernel(PD68State *s, const char *name, uint64_t ram)
{
    g_autofree char *file = NULL;
    g_autoptr(GError) err = NULL;
    uint32_t text, data, text_at, data_at;
    gsize size;

    if (!g_file_get_contents(name, &file, &size, &err)) {
        error_report("pd68: %s", err->message);
        exit(1);
    }
    if (size < OBJECT_HEADER + 8 || (uint8_t)file[0] != OBJECT_MAGIC) {
        error_report("pd68: %s is not a Whitesmiths object file", name);
        exit(1);
    }
    text = ldl_be_p(file + 4);
    data = ldl_be_p(file + 8);
    text_at = ldl_be_p(file + 20);
    data_at = ldl_be_p(file + 24);
    if (text < 8 || (uint64_t)OBJECT_HEADER + text + data > size ||
        (uint64_t)text_at + text > ram || (uint64_t)data_at + data > ram) {
        error_report("pd68: %s does not fit", name);
        exit(1);
    }
    rom_add_blob_fixed("pd68.text", file + OBJECT_HEADER, text, text_at);
    rom_add_blob_fixed("pd68.data", file + OBJECT_HEADER + text, data,
                       data_at);
    s->has_kernel = true;
    s->kernel_stack = ldl_be_p(file + OBJECT_HEADER);
    s->kernel_entry = ldl_be_p(file + OBJECT_HEADER + 4);
}

static void pd68_attach(DeviceState *dev, const char *prop,
                        BlockInterfaceType type, int unit)
{
    DriveInfo *dinfo = drive_get(type, 0, unit);

    if (dinfo) {
        qdev_prop_set_drive_err(dev, prop, blk_by_legacy_dinfo(dinfo),
                                &error_fatal);
    }
}

static void pd68_init(MachineState *machine)
{
    PD68State *s = PD68_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();
    SysBusDevice *sbd;
    DeviceState *dev;

    if (machine->ram_size < 256 * KiB || machine->ram_size > RAM_MAX ||
        machine->ram_size % (64 * KiB)) {
        error_report("pd68: the memory is 256 KB to 3584 KB, in steps of "
                     "64 KB");
        exit(1);
    }

    s->cpu = M68K_CPU(cpu_create(machine->cpu_type));
    m68k_cpu_set_board_mmu(s->cpu, pd68_translate, s);
    memory_region_add_subregion(sysmem, 0, machine->ram);
    memory_region_init_ram(&s->ram_disk, NULL, "pd68.ram-disk",
                           RAM_DISK_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, RAM_DISK_BASE, &s->ram_disk);
    if (machine->kernel_filename) {
        pd68_load_kernel(s, machine->kernel_filename, machine->ram_size);
    }
    pd68_load_rom(s, machine->firmware ?: "pd68.rom");

    dev = qdev_new(TYPE_WD1002SHD);
    s->sasi = WD1002SHD(dev);
    pd68_attach(dev, "drive0", IF_IDE, 0);
    pd68_attach(dev, "drive1", IF_IDE, 1);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);

    dev = qdev_new(TYPE_MC68230);
    s->pit = MC68230(dev);
    qdev_prop_set_uint32(dev, "clock-hz", 8000000);
    mc68230_connect(s->pit, &pd68_sasi_ops, s);
    sbd = SYS_BUS_DEVICE(dev);
    sysbus_realize_and_unref(sbd, &error_fatal);
    sysbus_connect_irq(sbd, 0, qemu_allocate_irq(pd68_set_irq, s,
                                                 LEVEL_SASI));
    sysbus_connect_irq(sbd, 1, qemu_allocate_irq(pd68_set_irq, s,
                                                 LEVEL_TIMER));
    sysbus_connect_irq(SYS_BUS_DEVICE(s->sasi), 0,
                       qemu_allocate_irq(pd68_sasi_req, s, 0));
    memory_region_init_io(&s->pit_io, OBJECT(s), &pd68_pit_ops, s,
                          "pd68.pit", 0x40);
    memory_region_add_subregion(sysmem, PIT_BASE, &s->pit_io);

    dev = qdev_new(TYPE_WD1772);
    s->fdc = WD1772(dev);
    s->fdc->ndrives = 2;
    qdev_prop_set_bit(dev, "wd2797", true);
    qdev_prop_set_uint16(dev, "sector-size", 512);
    pd68_attach(dev, "drive0", IF_FLOPPY, 0);
    pd68_attach(dev, "drive1", IF_FLOPPY, 1);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    memory_region_init_io(&s->fdc_io, OBJECT(s), &pd68_fdc_ops, s,
                          "pd68.fdc", 8);
    memory_region_add_subregion(sysmem, FDC_BASE, &s->fdc_io);
    memory_region_init_io(&s->latch_io, OBJECT(s), &pd68_latch_ops, s,
                          "pd68.latch", 2);
    memory_region_add_subregion(sysmem, LATCH_BASE, &s->latch_io);

    for (int i = 0; i < PORTS; i++) {
        PD68Port *port = &s->port[i];

        dev = qdev_new(TYPE_SCN2661);
        port->chip = SCN2661(dev);
        qdev_prop_set_chr(dev, "chardev", serial_hd(i));
        sbd = SYS_BUS_DEVICE(dev);
        sysbus_realize_and_unref(sbd, &error_fatal);
        sysbus_connect_irq(sbd, 0, qemu_allocate_irq(pd68_set_irq, s,
                                                     LEVEL_CONSOLE - i));
        memory_region_init_io(&port->mmio, OBJECT(s), &pd68_port_ops,
                              port->chip, "pd68.epci", 8);
        memory_region_add_subregion(sysmem, EPCI_BASE - i * EPCI_STEP,
                                    &port->mmio);
    }
}

static const VMStateDescription vmstate_pd68 = {
    .name = "pd68",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(levels, PD68State),
        VMSTATE_UINT16(latch, PD68State),
        VMSTATE_END_OF_LIST()
    }
};

static void pd68_machine_init(MachineState *machine)
{
    pd68_init(machine);
    vmstate_register(NULL, 0, &vmstate_pd68, PD68_MACHINE(machine));
}

static void pd68_class_init(ObjectClass *oc, const void *data)
{
    static const char * const valid_cpu_types[] = {
        M68K_CPU_TYPE_NAME("m68000"),
        M68K_CPU_TYPE_NAME("m68010"),
        NULL
    };
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "PD68 Monoboard";
    mc->init = pd68_machine_init;
    mc->reset = pd68_reset;
    mc->default_cpu_type = M68K_CPU_TYPE_NAME("m68000");
    mc->valid_cpu_types = valid_cpu_types;
    mc->default_ram_size = RAM_MAX;
    mc->default_ram_id = "pd68.ram";
    mc->max_cpus = 1;
    mc->block_default_type = IF_IDE;
    mc->no_cdrom = 1;
    mc->no_parallel = 1;
}

static const TypeInfo pd68_types[] = {
    {
        .name = TYPE_PD68_MACHINE,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(PD68State),
        .class_init = pd68_class_init,
    },
};

DEFINE_TYPES(pd68_types)
