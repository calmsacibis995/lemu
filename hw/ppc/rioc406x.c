/*
 * QEMU Creative Electronic Systems (CES) RIOC 406x board
 *
 * The 4063 uses a PowerPC 603e and the 4064 a PowerPC 604e.  The board
 * contains an IBM 27-82660 PCI bridge, a CES SIC 6351 interrupt controller,
 * local SRAM, flash, an M48T59 RTC/NVRAM, two UARTs, and PCI devices.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/datadir.h"
#include "qemu/error-report.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/core/boards.h"
#include "hw/core/cpu.h"
#include "hw/core/irq.h"
#include "hw/core/loader.h"
#include "hw/core/or-irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/char/serial.h"
#include "hw/char/serial-mm.h"
#include "hw/pci/pci.h"
#include "hw/pci/pci_bus.h"
#include "hw/pci/pci_device.h"
#include "hw/pci-host/lanai-kauai.h"
#include "hw/ppc/ppc.h"
#include "hw/ppc/rioc406x.h"
#include "hw/rtc/m48t59.h"
#include "system/address-spaces.h"
#include "system/kvm.h"
#include "system/qtest.h"
#include "system/reset.h"
#include "system/runstate.h"
#include "system/system.h"
#include "target/ppc/cpu-qom.h"
#include "cpu.h"

#define TYPE_RIOC406X_MACHINE  MACHINE_TYPE_NAME("rioc406x")
#define TYPE_RIOC4063_MACHINE  MACHINE_TYPE_NAME("rioc4063")
#define TYPE_RIOC4064_MACHINE  MACHINE_TYPE_NAME("rioc4064")

#define RIOC_RAM_MAX          (256 * MiB)
#define RIOC_SRAM_SIZE        (128 * KiB)
#define RIOC_FLASH_SIZE       (2 * MiB)
#define RIOC_PCI_IO_BASE      0x01000000
#define RIOC_SIC_IACK         0x0140b000
#define RIOC_SIC_REGS         0x0140b400
#define RIOC_LOCAL_REGS       0x0140bd00
#define RIOC_ZCIO_REGS        0x0140b800
#define RIOC_PC87312_CFG      0x0140ce60
#define RIOC_UART1            0x0140cfe0
#define RIOC_UART2            0x0140cbe0
#define RIOC_FIFO_PORTS       0x0140e000
#define RIOC_FIFO_PORT_SIZE   0x400
#define RIOC_FIFO_DEPTH       255

#define RIOC_PCI_SRAM         0x3e000000
#define RIOC_FIFO_CONTROL     0x1dfc0
#define RIOC_FIFO_STORAGE     0x1e000
#define RIOC_PCI_RTC          0x3e200000

typedef struct Rioc406xMachineState Rioc406xMachineState;

typedef struct RiocFifoState {
    Rioc406xMachineState *board;
    unsigned index;
    uint8_t count;
    uint8_t read_ptr;
    uint16_t write_ptr;
    MemoryRegion port;
} RiocFifoState;

struct Rioc406xMachineState {
    MachineState parent_obj;

    PowerPCCPU *cpu;
    LanaiKauaiState *bridge;
    RiocSicState *sic;

    MemoryRegion sram;
    MemoryRegion local;
    MemoryRegion pc87312;
    MemoryRegion zcio;
    MemoryRegion rtc_mmio;
    Nvram *rtc;
    RiocFifoState fifo[8];
    MemoryRegion fifo_control;

    uint32_t local_regs[8];
    uint32_t zcio_regs[4];
    uint8_t pc87312_regs[3];
    uint8_t pc87312_selected;
    bool boot_jump;
    qemu_irq local_smi;
};

typedef struct RiocIrqAdapter {
    RiocSicState *sic;
    enum RiocSicSource source;
    bool invert;
} RiocIrqAdapter;

static void rioc_irq_adapter(void *opaque, int n, int level)
{
    RiocIrqAdapter *a = opaque;

    rioc_sic_set_input(a->sic, a->source, a->invert ? !level : level);
}

static qemu_irq rioc_sic_irq(RiocSicState *sic, enum RiocSicSource source,
                             bool invert)
{
    RiocIrqAdapter *a = g_new0(RiocIrqAdapter, 1);

    a->sic = sic;
    a->source = source;
    a->invert = invert;
    return qemu_allocate_irq(rioc_irq_adapter, a, 0);
}

static uint8_t rioc_board_iack(void *opaque)
{
    return rioc_sic_iack(RIOC_SIC(opaque));
}

/* PC 87312 configuration index/data pair. */
static uint64_t rioc_pc87312_read(void *opaque, hwaddr addr, unsigned size)
{
    Rioc406xMachineState *s = opaque;

    if (addr & 4) {
        return s->pc87312_selected < 3 ?
               s->pc87312_regs[s->pc87312_selected] : 0;
    }
    return s->pc87312_selected;
}

static void rioc_pc87312_write(void *opaque, hwaddr addr, uint64_t val,
                               unsigned size)
{
    Rioc406xMachineState *s = opaque;

    if (!(addr & 4)) {
        s->pc87312_selected = val;
        return;
    }
    if (s->pc87312_selected < 3) {
        s->pc87312_regs[s->pc87312_selected] = val;
    }
}

static const MemoryRegionOps rioc_pc87312_ops = {
    .read = rioc_pc87312_read,
    .write = rioc_pc87312_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 1,
    .impl.max_access_size = 1,
};

/* The board-level Z-CIO register window. */
static uint64_t rioc_zcio_read(void *opaque, hwaddr addr, unsigned size)
{
    Rioc406xMachineState *s = opaque;
    uint32_t word = s->zcio_regs[addr >> 2];
    unsigned shift = (addr & 3) * 8;

    return (word >> shift) & (size == 4 ? 0xffffffffU :
                              MAKE_64BIT_MASK(0, size * 8));
}

static void rioc_zcio_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    Rioc406xMachineState *s = opaque;
    hwaddr aligned = addr & ~3;
    unsigned shift = (addr & 3) * 8;
    uint32_t mask = size == 4 ? 0xffffffffU : MAKE_64BIT_MASK(0, size * 8);
    uint32_t old = s->zcio_regs[aligned >> 2];

    s->zcio_regs[aligned >> 2] = (old & ~(mask << shift)) |
                                 (((uint32_t)val & mask) << shift);
}

static const MemoryRegionOps rioc_zcio_ops = {
    .read = rioc_zcio_read,
    .write = rioc_zcio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static uint32_t rioc_local_read_word(Rioc406xMachineState *s, hwaddr offset)
{
    switch (offset) {
    case 0x00:
        return s->local_regs[0] | 0x08;
    case 0x04:
        return (s->local_regs[1] & ~0x04) | 0x04;
    case 0x08:
        return s->local_regs[2] | 0x05;
    case 0x0c:
        return (s->local_regs[3] & ~0x07) | 0x06 | (s->boot_jump ? 1 : 0);
    case 0x10:
    case 0x14:
        return s->local_regs[offset >> 2];
    default:
        return 0;
    }
}

static void rioc_local_write_word(Rioc406xMachineState *s, hwaddr offset,
                                  uint32_t val)
{
    switch (offset) {
    case 0x00:
        s->local_regs[0] = (s->local_regs[0] & ~0x04) | (val & 0x04);
        break;
    case 0x04:
        s->local_regs[1] = (s->local_regs[1] & ~0x0b) | (val & 0x0b);
        break;
    case 0x08:
        s->local_regs[2] = val;
        break;
    case 0x0c:
        if (val & 0x08) {
            qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        }
        break;
    case 0x10:
        s->local_regs[4] = val & 3;
        if (s->local_smi) {
            qemu_set_irq(s->local_smi, val & 1);
        }
        break;
    case 0x14:
        s->local_regs[5] = val & 0x0f;
        rioc_sic_set_mask(s->sic, val & 7, val & 0x08);
        break;
    default:
        break;
    }
}

static uint64_t rioc_local_read(void *opaque, hwaddr addr, unsigned size)
{
    Rioc406xMachineState *s = opaque;
    uint32_t word = rioc_local_read_word(s, addr & ~3);
    unsigned shift = (addr & 3) * 8;

    return (word >> shift) & (size == 4 ? 0xffffffffU :
                              MAKE_64BIT_MASK(0, size * 8));
}

static void rioc_local_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    Rioc406xMachineState *s = opaque;
    hwaddr aligned = addr & ~3;
    unsigned shift = (addr & 3) * 8;
    uint32_t mask = size == 4 ? 0xffffffffU : MAKE_64BIT_MASK(0, size * 8);
    uint32_t old = rioc_local_read_word(s, aligned);
    uint32_t new = (old & ~(mask << shift)) |
                   (((uint32_t)val & mask) << shift);

    rioc_local_write_word(s, aligned, new);
}

static const MemoryRegionOps rioc_local_ops = {
    .read = rioc_local_read,
    .write = rioc_local_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static uint64_t rioc_fifo_mask(unsigned size)
{
    return size == 4 ? 0xffffffffU : MAKE_64BIT_MASK(0, size * 8);
}

static hwaddr rioc_fifo_storage_addr(RiocFifoState *f, unsigned ptr)
{
    return RIOC_PCI_SRAM + RIOC_FIFO_STORAGE +
           f->index * RIOC_FIFO_PORT_SIZE +
           (ptr % RIOC_FIFO_DEPTH) * sizeof(uint32_t);
}

static uint32_t rioc_fifo_load(RiocFifoState *f, unsigned ptr)
{
    MemTxResult r = MEMTX_OK;
    uint32_t val = address_space_ldl_le(&f->board->bridge->pci_memory_as,
                                        rioc_fifo_storage_addr(f, ptr),
                                        MEMTXATTRS_UNSPECIFIED, &r);

    return r == MEMTX_OK ? val : 0;
}

static void rioc_fifo_store(RiocFifoState *f, unsigned ptr, uint32_t val)
{
    address_space_stl_le(&f->board->bridge->pci_memory_as,
                         rioc_fifo_storage_addr(f, ptr), val,
                         MEMTXATTRS_UNSPECIFIED, NULL);
}

static void rioc_fifo_sync(Rioc406xMachineState *s, unsigned index)
{
    RiocFifoState *f = &s->fifo[index];

    rioc_sic_set_input(s->sic,
                       (enum RiocSicSource)(RIOC_SIC_FIFO0_EMPTY + index),
                       f->count == 0 ? 0 : 1);
    rioc_sic_set_input(s->sic,
                       (enum RiocSicSource)(RIOC_SIC_FIFO0_FULL + index),
                       f->count == RIOC_FIFO_DEPTH);
}

static MemTxResult rioc_fifo_port_read_with_attrs(void *opaque, hwaddr addr,
                                                   uint64_t *data,
                                                   unsigned size,
                                                   MemTxAttrs attrs)
{
    RiocFifoState *f = opaque;
    uint32_t word;
    unsigned shift = (addr & 3) * 8;

    (void)attrs;
    if (!f->count) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "rioc406x: FIFO%d read while empty\n", f->index);
        lanai_kauai_target_abort(f->board->bridge);
        *data = rioc_fifo_mask(size);
        return MEMTX_ERROR;
    }

    word = rioc_fifo_load(f, f->read_ptr);
    f->read_ptr = (f->read_ptr + 1) % RIOC_FIFO_DEPTH;
    f->count--;
    rioc_fifo_sync(f->board, f->index);
    *data = (word >> shift) & rioc_fifo_mask(size);
    return MEMTX_OK;
}

static MemTxResult rioc_fifo_port_write_with_attrs(void *opaque, hwaddr addr,
                                                    uint64_t val,
                                                    unsigned size,
                                                    MemTxAttrs attrs)
{
    RiocFifoState *f = opaque;
    uint32_t mask = rioc_fifo_mask(size);
    unsigned shift = (addr & 3) * 8;
    uint32_t old;
    uint32_t data;

    (void)attrs;
    if (f->count == RIOC_FIFO_DEPTH) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "rioc406x: FIFO%d write while full\n", f->index);
        lanai_kauai_target_abort(f->board->bridge);
        return MEMTX_ERROR;
    }

    old = rioc_fifo_load(f, f->write_ptr);
    data = (old & ~(mask << shift)) |
           (((uint32_t)val & mask) << shift);
    rioc_fifo_store(f, f->write_ptr, data);
    f->write_ptr = (f->write_ptr + 1) % RIOC_FIFO_DEPTH;
    f->count++;
    rioc_fifo_sync(f->board, f->index);
    return MEMTX_OK;
}

static const MemoryRegionOps rioc_fifo_port_ops = {
    .read_with_attrs = rioc_fifo_port_read_with_attrs,
    .write_with_attrs = rioc_fifo_port_write_with_attrs,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static uint32_t rioc_fifo_control_word(RiocFifoState *f, unsigned reg)
{
    if (reg) {
        return f->read_ptr;
    }
    return f->count | ((uint32_t)(f->write_ptr & 0x1ff) << 15);
}

static uint64_t rioc_fifo_control_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    Rioc406xMachineState *s = opaque;
    unsigned index = addr >> 3;
    unsigned reg = (addr >> 2) & 1;
    uint32_t word;
    unsigned shift = (addr & 3) * 8;

    if (index >= ARRAY_SIZE(s->fifo)) {
        return 0;
    }
    word = rioc_fifo_control_word(&s->fifo[index], reg);
    return (word >> shift) & rioc_fifo_mask(size);
}

static void rioc_fifo_control_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size)
{
    Rioc406xMachineState *s = opaque;
    unsigned index = addr >> 3;
    unsigned reg;
    hwaddr aligned = addr & ~3;
    unsigned shift = (addr & 3) * 8;
    uint32_t mask = rioc_fifo_mask(size);
    uint32_t old;
    uint32_t new;
    RiocFifoState *f;

    if (index >= ARRAY_SIZE(s->fifo)) {
        return;
    }
    f = &s->fifo[index];
    reg = (aligned >> 2) & 1;
    old = rioc_fifo_control_word(f, reg);
    new = (old & ~(mask << shift)) |
          (((uint32_t)val & mask) << shift);
    if (reg) {
        f->read_ptr = new & 0xff;
    } else {
        f->count = new & 0xff;
        f->write_ptr = (new >> 15) & 0x1ff;
    }
    rioc_fifo_sync(s, index);
}

static const MemoryRegionOps rioc_fifo_control_ops = {
    .read = rioc_fifo_control_read,
    .write = rioc_fifo_control_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static void rioc_init_fifos(Rioc406xMachineState *s)
{
    int i;

    memory_region_init_io(&s->fifo_control, OBJECT(s->bridge),
                          &rioc_fifo_control_ops, s,
                          "rioc406x.fifo-control", 0x40);
    memory_region_add_subregion_overlap(&s->bridge->pci_memory,
                                        RIOC_PCI_SRAM + RIOC_FIFO_CONTROL,
                                        &s->fifo_control, 1);

    for (i = 0; i < ARRAY_SIZE(s->fifo); i++) {
        RiocFifoState *f = &s->fifo[i];
        g_autofree char *name = g_strdup_printf("rioc406x.fifo%d", i);

        f->board = s;
        f->index = i;
        memory_region_init_io(&f->port, OBJECT(s->bridge),
                              &rioc_fifo_port_ops, f, name,
                              RIOC_FIFO_PORT_SIZE);
        memory_region_add_subregion(&s->bridge->pci_io,
                                    RIOC_FIFO_PORTS + i * RIOC_FIFO_PORT_SIZE,
                                    &f->port);
    }
}

static void rioc_init_flash(Rioc406xMachineState *s, MachineState *machine)
{
    static const hwaddr aliases[] = {
        0x3e800000, 0x3ea00000, /* flash bank 2, two mirrors */
        0x3ec00000, 0x3ee00000, /* flash bank 1, two mirrors */
        0x3f800000, 0x3fa00000, 0x3fc00000, 0x3fe00000,
    };
    const char *name = machine->firmware ?: "rioc406x-flash.bin";
    g_autofree char *filename = qemu_find_file(QEMU_FILE_TYPE_BIOS, name);
    MemoryRegion *rom;
    unsigned i;

    if (!filename && !qtest_enabled()) {
        error_report("rioc406x: no boot flash, give it with -bios");
        exit(EXIT_FAILURE);
    }
    rom = g_new0(MemoryRegion, 1);
    memory_region_init_ram(rom, OBJECT(s->bridge), "rioc406x.flash",
                           RIOC_FLASH_SIZE, &error_fatal);
    if (filename && load_image_mr(filename, rom) < 0) {
        error_report("rioc406x: could not load boot flash '%s'", filename);
        exit(EXIT_FAILURE);
    }
    for (i = 0; i < ARRAY_SIZE(aliases); i++) {
        MemoryRegion *alias = g_new0(MemoryRegion, 1);

        memory_region_init_alias(alias, OBJECT(s->bridge),
                                 "rioc406x.flash-alias", rom, 0,
                                 RIOC_FLASH_SIZE);
        memory_region_add_subregion(&s->bridge->pci_memory, aliases[i], alias);
    }
}

/*
 * The RIOC puts each M48T59 byte in the low lane of a 32-bit word.  The
 * chip itself is byte contiguous, so translate the board aperture here.
 */
static uint64_t rioc_rtc_read(void *opaque, hwaddr addr, unsigned size)
{
    Rioc406xMachineState *s = opaque;
    NvramClass *nc = NVRAM_GET_CLASS(s->rtc);
    uint32_t word = nc->read(s->rtc, addr >> 2) & 0xff;
    unsigned shift = (addr & 3) * 8;

    return (word >> shift) & (size == 4 ? 0xffffffffU :
                              MAKE_64BIT_MASK(0, size * 8));
}

static void rioc_rtc_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    Rioc406xMachineState *s = opaque;
    NvramClass *nc = NVRAM_GET_CLASS(s->rtc);

    if (!(addr & 3)) {
        nc->write(s->rtc, addr >> 2, val & 0xff);
    }
}

static const MemoryRegionOps rioc_rtc_ops = {
    .read = rioc_rtc_read,
    .write = rioc_rtc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static void rioc_init_rtc(Rioc406xMachineState *s, MachineState *machine)
{
    DeviceState *dev = qdev_new("sysbus-m48t59");
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    object_property_add_child(OBJECT(machine), "rtc", OBJECT(dev));
    sysbus_realize_and_unref(sbd, &error_fatal);
    s->rtc = NVRAM(dev);
    memory_region_init_io(&s->rtc_mmio, OBJECT(s->bridge), &rioc_rtc_ops, s,
                          "rioc406x.rtc", 0x8000);
    memory_region_add_subregion(&s->bridge->pci_memory, RIOC_PCI_RTC,
                                &s->rtc_mmio);
    sysbus_connect_irq(sbd, 0, rioc_sic_irq(s->sic, RIOC_SIC_RTC, true));
}

static void rioc_init_uarts(Rioc406xMachineState *s)
{
    static const hwaddr bases[] = { RIOC_UART1, RIOC_UART2 };
    static const enum RiocSicSource sources[] = {
        RIOC_SIC_SERIAL0, RIOC_SIC_SERIAL1,
    };
    int i;

    for (i = 0; i < 2; i++) {
        Chardev *chr = serial_hd(i);

        if (!chr) {
            g_autofree char *label = g_strdup_printf("rioc-serial%d", i);

            chr = qemu_chr_new(label, "null", NULL);
        }
        serial_mm_init(&s->bridge->pci_io, bases[i], 2,
                       rioc_sic_irq(s->sic, sources[i], true), 115200, chr,
                       DEVICE_LITTLE_ENDIAN);
    }
}

static void rioc_init_pci_devices(Rioc406xMachineState *s)
{
    DeviceState *bridge_dev = DEVICE(s->bridge);
    PCIBus *bus = PCI_BUS(qdev_get_child_bus(bridge_dev, "pci.0"));
    PCIDevice *nic;

    if (!bus) {
        error_report("rioc406x: could not create PCI host controller");
        exit(EXIT_FAILURE);
    }

    /* PCI device 1 is slot 0 on the RIOC, with the IBM bridge at device 0. */
    static const uint8_t mac[] = { 0x00, 0x8a, 0xa2, 0xa0, 0xb2, 0x00 };

    nic = pci_new(PCI_DEVFN(1, 0), "pcnet");
    qdev_prop_set_macaddr(DEVICE(nic), "mac", mac);
    pci_realize_and_unref(nic, bus, &error_fatal);

    qdev_connect_gpio_out(bridge_dev, 0,
                          rioc_sic_irq(s->sic, RIOC_SIC_LAN, true));
    qdev_connect_gpio_out(bridge_dev, 1,
                          rioc_sic_irq(s->sic, RIOC_SIC_PMC2, true));
    qdev_connect_gpio_out(bridge_dev, 2,
                          rioc_sic_irq(s->sic, RIOC_SIC_PCIEXT1, true));
    qdev_connect_gpio_out(bridge_dev, 3,
                          rioc_sic_irq(s->sic, RIOC_SIC_INT_A, true));
}

static void rioc406x_init(MachineState *machine)
{
    Rioc406xMachineState *s = (Rioc406xMachineState *)machine;
    DeviceState *sic_dev, *bridge_dev, *or_dev;
    SysBusDevice *sic_sbd;
    Object *obj = OBJECT(machine);

    if (kvm_enabled()) {
        error_report("machine %s does not support the KVM accelerator",
                     MACHINE_GET_CLASS(machine)->name);
        exit(EXIT_FAILURE);
    }
    if (machine->ram_size > RIOC_RAM_MAX) {
        error_report("rioc406x: at most 256 MiB of RAM");
        exit(EXIT_FAILURE);
    }

    s->cpu = POWERPC_CPU(cpu_create(machine->cpu_type));
    qdev_realize_and_unref(DEVICE(s->cpu), NULL, &error_fatal);
    if (PPC_INPUT(&s->cpu->env) != PPC_FLAGS_INPUT_6xx) {
        error_report("rioc406x: only PowerPC 60x-bus CPUs are supported");
        exit(EXIT_FAILURE);
    }
    cpu_ppc_tb_init(&s->cpu->env, 66000000 / 4);

    /* Interrupt controller and its two CPU outputs. */
    sic_dev = qdev_new(TYPE_RIOC406X_SIC);
    s->sic = RIOC_SIC(sic_dev);
    object_property_add_child(obj, "sic", OBJECT(sic_dev));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(sic_dev), &error_fatal);
    sic_sbd = SYS_BUS_DEVICE(sic_dev);

    or_dev = qdev_new(TYPE_OR_IRQ);
    qdev_prop_set_uint16(or_dev, "num-lines", 2);
    qdev_realize_and_unref(or_dev, NULL, &error_fatal);
    qdev_connect_gpio_out(sic_dev, RIOC_SIC_IRQ_NMI,
                          qdev_get_gpio_in(or_dev, 0));
    qdev_connect_gpio_out(or_dev, 0,
                          qdev_get_gpio_in(DEVICE(s->cpu), PPC6xx_INPUT_SMI));
    s->local_smi = qdev_get_gpio_in(or_dev, 1);
    qdev_connect_gpio_out(sic_dev, RIOC_SIC_IRQ_INT,
                          qdev_get_gpio_in(DEVICE(s->cpu), PPC6xx_INPUT_INT));

    /* PCI bridge and its CPU/PCI address spaces. */
    bridge_dev = qdev_new(TYPE_LANAI_KAUAI_PCI_HOST_BRIDGE);
    s->bridge = LANAI_KAUAI_PCI_HOST_BRIDGE(bridge_dev);
    object_property_set_link(OBJECT(bridge_dev), "ram", OBJECT(machine->ram),
                             &error_fatal);
    object_property_add_child(obj, "lanai-kauai", OBJECT(bridge_dev));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(bridge_dev), &error_fatal);
    lanai_kauai_set_iack(s->bridge, rioc_board_iack, s->sic);

    memory_region_add_subregion(&s->bridge->pci_io, RIOC_SIC_IACK,
                                sysbus_mmio_get_region(sic_sbd, 0));
    memory_region_add_subregion(&s->bridge->pci_io, RIOC_SIC_REGS,
                                sysbus_mmio_get_region(sic_sbd, 1));

    /* Local SRAM and flash are visible through the PCI memory window. */
    memory_region_init_ram(&s->sram, OBJECT(s->bridge), "rioc406x.sram",
                           RIOC_SRAM_SIZE,
                           &error_fatal);
    memory_region_add_subregion(&s->bridge->pci_memory, RIOC_PCI_SRAM,
                                &s->sram);
    rioc_init_flash(s, machine);
    rioc_init_rtc(s, machine);

    /* Board local registers and the two serial/timer configuration windows. */
    memory_region_init_io(&s->local, OBJECT(s->bridge), &rioc_local_ops, s,
                          "rioc406x.local", 0x20);
    memory_region_add_subregion(&s->bridge->pci_io, RIOC_LOCAL_REGS, &s->local);
    memory_region_init_io(&s->pc87312, OBJECT(s->bridge), &rioc_pc87312_ops, s,
                          "rioc406x.pc87312", 8);
    memory_region_add_subregion(&s->bridge->pci_io, RIOC_PC87312_CFG,
                                &s->pc87312);
    memory_region_init_io(&s->zcio, OBJECT(s->bridge), &rioc_zcio_ops, s,
                          "rioc406x.zcio", 0x10);
    memory_region_add_subregion(&s->bridge->pci_io, RIOC_ZCIO_REGS, &s->zcio);
    rioc_init_uarts(s);

    rioc_init_fifos(s);
    rioc_init_pci_devices(s);
}

static void rioc406x_reset(MachineState *machine, ResetType type)
{
    Rioc406xMachineState *s = (Rioc406xMachineState *)machine;
    int i;

    qemu_devices_reset(type);
    memset(s->local_regs, 0, sizeof(s->local_regs));
    memset(s->zcio_regs, 0, sizeof(s->zcio_regs));
    memset(s->pc87312_regs, 0, sizeof(s->pc87312_regs));
    s->pc87312_regs[0] = 0x07;
    s->pc87312_regs[1] = 0x10;
    s->pc87312_regs[2] = 0x00;
    s->pc87312_selected = 0;
    for (i = 0; i < ARRAY_SIZE(s->fifo); i++) {
        s->fifo[i].count = 0;
        s->fifo[i].read_ptr = 0;
        s->fifo[i].write_ptr = 0;
        rioc_fifo_sync(s, i);
    }
    if (s->local_smi) {
        qemu_set_irq(s->local_smi, 0);
    }
}

static bool rioc_get_boot_jump(Object *obj, Error **errp)
{
    return ((Rioc406xMachineState *)obj)->boot_jump;
}

static void rioc_set_boot_jump(Object *obj, bool value, Error **errp)
{
    ((Rioc406xMachineState *)obj)->boot_jump = value;
}

static void rioc406x_common_class_init(ObjectClass *oc, const char *desc,
                                       const char *cpu_type)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = desc;
    mc->init = rioc406x_init;
    mc->reset = rioc406x_reset;
    mc->max_cpus = 1;
    mc->default_cpus = 1;
    mc->default_ram_size = 16 * MiB;
    mc->default_ram_id = "rioc406x.ram";
    mc->default_cpu_type = cpu_type;
    mc->default_display = "none";
    object_class_property_add_bool(oc, "boot-jump", rioc_get_boot_jump,
                                   rioc_set_boot_jump);
}

static void rioc406x_machine_class_init(ObjectClass *oc, const void *data)
{
    rioc406x_common_class_init(oc, "CES RIOC 406x PowerPC I/O board",
                               POWERPC_CPU_TYPE_NAME("604e_v2.4"));
}

static void rioc4063_machine_class_init(ObjectClass *oc, const void *data)
{
    rioc406x_common_class_init(oc, "CES RIOC 4063 PowerPC I/O board",
                               POWERPC_CPU_TYPE_NAME("603e_v4.1"));
}

static void rioc4064_machine_class_init(ObjectClass *oc, const void *data)
{
    rioc406x_common_class_init(oc, "CES RIOC 4064 PowerPC I/O board",
                               POWERPC_CPU_TYPE_NAME("604e_v2.4"));
}

static const TypeInfo rioc406x_machine_types[] = {
    {
        .name = TYPE_RIOC406X_MACHINE,
        .parent = TYPE_MACHINE,
        .abstract = true,
        .instance_size = sizeof(Rioc406xMachineState),
        .class_init = rioc406x_machine_class_init,
    },
    {
        .name = TYPE_RIOC4063_MACHINE,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(Rioc406xMachineState),
        .class_init = rioc4063_machine_class_init,
    },
    {
        .name = TYPE_RIOC4064_MACHINE,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(Rioc406xMachineState),
        .class_init = rioc4064_machine_class_init,
    },
};

DEFINE_TYPES(rioc406x_machine_types)
