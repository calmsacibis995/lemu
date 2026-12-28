/*
 * Intel Cyclone EP80960BB evaluation board with an 80960KB (Kx) CPU
 * module.
 *
 * Memory map (Cyclone EP/PCI Hardware Reference, Figure 3-2):
 *   0x00000000 - 256 KiB boot ROM (IMI boot block at address 0)
 *   0xa0000000 - DRAM (-m, default 2 MiB, 2 to 32 MiB)
 *   0xb0000000 - 16C550 UART (registers spaced 4 bytes)
 *   0xe0000000 - expansion flash (not modelled)
 *   0xf0000000 - CPU module boot ROM for Cx/Jx/Hx (not used by Kx)
 *
 * The UART is polled because the initial i960 CPU model does not deliver
 * external interrupts.  The Cyclone Kx switch INT1 connects the UART to
 * the CPU interrupt pin, and that pin is wired to CPU GPIO 1 here.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qemu/datadir.h"
#include "qapi/error.h"
#include "elf.h"
#include "hw/core/boards.h"
#include "hw/core/cpu.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/char/serial-mm.h"
#include "system/reset.h"
#include "system/system.h"
#include "target/i960/cpu.h"

#define TYPE_CYCLONE_MACHINE MACHINE_TYPE_NAME("cyclone")

#define CYCLONE_ROM_BASE     0x00000000
#define CYCLONE_ROM_SIZE     (256 * KiB)
#define CYCLONE_RAM_BASE     0xa0000000
#define CYCLONE_UART_BASE    0xb0000000
#define CYCLONE_UART_SHIFT   2
#define CYCLONE_ELF_MACHINE  22    /* EM_960 */

typedef struct CycloneMachineState {
    MachineState parent_obj;
    MemoryRegion rom;
    uint32_t entry;
    uint32_t boot_entry;
    uint32_t boot_sat;
    uint32_t boot_prcb;
    bool has_kernel;
} CycloneMachineState;

typedef struct CycloneMachineClass {
    MachineClass parent_class;
} CycloneMachineClass;

DECLARE_OBJ_CHECKERS(CycloneMachineState, CycloneMachineClass,
                     CYCLONE_MACHINE, TYPE_CYCLONE_MACHINE)

/*
 * The 80960KB reads an initialization message from physical address 0.
 * The first eight words are the IMI header: word 0 is the SAT pointer,
 * word 1 the PRCB pointer, word 2 a checksum word, word 3 the starting
 * instruction pointer, and words 4-7 are reserved check words.  The
 * one's-complement sum of all eight words must be 0xFFFFFFFF.
 */
static bool cyclone_parse_imi(const uint8_t *buf, size_t len,
                              uint32_t *entry, uint32_t *sat,
                              uint32_t *prcb)
{
    uint32_t w[8];
    uint64_t sum = 0;
    int i;

    if (len < 32) {
        return false;
    }
    for (i = 0; i < 8; i++) {
        w[i] = ldl_le_p(buf + i * 4);
        sum += w[i];
    }
    while (sum >> 32) {
        sum = (sum & 0xffffffffu) + (sum >> 32);
    }
    if ((uint32_t)sum != 0xffffffffu) {
        return false;
    }
    *sat = w[0];
    *prcb = w[1];
    *entry = w[3];
    return true;
}

static void cyclone_load_kernel(CycloneMachineState *s, MachineState *ms)
{
    uint64_t entry = 0;
    ssize_t size;

    if (!ms->kernel_filename) {
        return;
    }

    size = load_elf(ms->kernel_filename, NULL, NULL, NULL, &entry,
                    NULL, NULL, NULL, ELFDATA2LSB, CYCLONE_ELF_MACHINE, 0, 0);
    if (size > 0) {
        s->entry = entry;
    } else {
        Error *err = NULL;

        size = load_image_targphys(ms->kernel_filename, CYCLONE_RAM_BASE,
                                   ms->ram_size, &err);
        if (size < 0) {
            error_report_err(err);
            exit(1);
        }
        s->entry = CYCLONE_RAM_BASE;
    }
    s->has_kernel = true;
}

static void cyclone_init(MachineState *ms)
{
    CycloneMachineState *s = CYCLONE_MACHINE(ms);
    MemoryRegion *sysmem = get_system_memory();
    CPUState *cs;
    I960CPU *cpu;
    qemu_irq uart_irq;

    if (ms->ram_size < 2 * MiB || ms->ram_size > 32 * MiB) {
        error_report("cyclone: RAM size must be 2 MB to 32 MB");
        exit(1);
    }

    memory_region_add_subregion(sysmem, CYCLONE_RAM_BASE, ms->ram);

    memory_region_init_rom(&s->rom, NULL, "cyclone.bootrom",
                           CYCLONE_ROM_SIZE, &error_fatal);
    if (ms->firmware) {
        g_autofree char *filename = qemu_find_file(QEMU_FILE_TYPE_BIOS,
                                                   ms->firmware);
        g_autofree gchar *contents = NULL;
        gsize contents_len = 0;

        if (!filename) {
            error_report("cyclone: could not find boot ROM '%s'",
                         ms->firmware);
            exit(1);
        }
        if (!g_file_get_contents(filename, &contents, &contents_len,
                                 NULL)) {
            error_report("cyclone: could not read boot ROM '%s'",
                         ms->firmware);
            exit(1);
        }
        if (!cyclone_parse_imi((const uint8_t *)contents, contents_len,
                               &s->boot_entry, &s->boot_sat, &s->boot_prcb)) {
            error_report("cyclone: boot ROM '%s' has no valid i960 IMI "
                         "header", ms->firmware);
            exit(1);
        }
        if (load_image_mr(filename, &s->rom) < 0) {
            error_report("cyclone: could not load boot ROM '%s' "
                         "(must fit in %u KiB)", ms->firmware,
                         (unsigned)(CYCLONE_ROM_SIZE / KiB));
            exit(1);
        }
    } else {
        g_autofree uint8_t *rom = g_malloc0(CYCLONE_ROM_SIZE);
        uint32_t start = 0x20;
        uint32_t loop = 0x08000000; /* b . (self loop) */
        uint32_t checksum;

        stl_le_p(rom + 0, 0);          /* SAT pointer */
        stl_le_p(rom + 4, 0);          /* PRCB pointer */
        stl_le_p(rom + 12, start);     /* first instruction */
        stl_le_p(rom + 16, 0);
        stl_le_p(rom + 20, 0);
        stl_le_p(rom + 24, 0);
        stl_le_p(rom + 28, 0);
        checksum = 0xffffffffu - start;
        stl_le_p(rom + 8, checksum);
        stl_le_p(rom + start, loop);
        rom_add_blob_fixed("cyclone.bootrom", rom, CYCLONE_ROM_SIZE,
                           CYCLONE_ROM_BASE);
        s->boot_entry = start;
        s->boot_sat = 0;
        s->boot_prcb = 0;
    }
    memory_region_add_subregion(sysmem, CYCLONE_ROM_BASE, &s->rom);

    cyclone_load_kernel(s, ms);

    cs = cpu_create(ms->cpu_type);
    cpu = I960_CPU(cs);
    if (s->has_kernel) {
        cpu->env.ip = s->entry;
    } else {
        cpu->env.ip = s->boot_entry;
        cpu->env.sat = s->boot_sat;
        cpu->env.prcb = s->boot_prcb;
    }

    uart_irq = qdev_get_gpio_in(DEVICE(cs), 1);
    serial_mm_init(sysmem, CYCLONE_UART_BASE, CYCLONE_UART_SHIFT, uart_irq,
                   1843200, serial_hd(0), DEVICE_LITTLE_ENDIAN);
}

static void cyclone_reset(MachineState *ms, ResetType type)
{
    CycloneMachineState *s = CYCLONE_MACHINE(ms);
    CPUState *cs;

    qemu_devices_reset(type);
    if (type != RESET_TYPE_SNAPSHOT_LOAD) {
        CPU_FOREACH(cs) {
            I960CPU *cpu = I960_CPU(cs);

            if (s->has_kernel) {
                cpu->env.ip = s->entry;
            } else {
                cpu->env.ip = s->boot_entry;
                cpu->env.sat = s->boot_sat;
                cpu->env.prcb = s->boot_prcb;
            }
        }
    }
}

static void cyclone_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);
    static const char * const valid_cpu_types[] = {
        TYPE_I960_KB_CPU,
        NULL
    };

    mc->desc = "Intel Cyclone EP80960BB (i960KB)";
    mc->init = cyclone_init;
    mc->reset = cyclone_reset;
    mc->max_cpus = 1;
    mc->default_cpu_type = TYPE_I960_KB_CPU;
    mc->valid_cpu_types = valid_cpu_types;
    mc->default_ram_size = 2 * MiB;
    mc->default_ram_id = "cyclone.ram";
    mc->default_display = "none";
    mc->no_parallel = 1;
    mc->no_floppy = 1;
    mc->no_cdrom = 1;
}

static const TypeInfo cyclone_types[] = {
    {
        .name = TYPE_CYCLONE_MACHINE,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(CycloneMachineState),
        .class_init = cyclone_class_init,
    },
};

DEFINE_TYPES(cyclone_types)
