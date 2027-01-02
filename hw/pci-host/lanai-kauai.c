/*
 * QEMU IBM 27-82660 ("Lanai-Kauai") PCI bridge
 *
 * The bridge implements the 60x-bus address decode, the two PCI
 * configuration mechanisms, and the indexed bridge control registers.
 * CompactPCI and the other PCI agents are provided by the board.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/pci_bus.h"
#include "hw/pci/pci_host.h"
#include "hw/pci-host/lanai-kauai.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/irq.h"
#include "system/address-spaces.h"
#include "qom/object.h"

#define LANAI_LOW_BASE       0x80000000
#define LANAI_LOW_SIZE       0x00800000
#define LANAI_CONFIG_BASE    0x80800000
#define LANAI_CONFIG_SIZE    0x00800000
#define LANAI_HIGH_IO_BASE   0x81000000
#define LANAI_HIGH_IO_SIZE   0x3e800000
#define LANAI_BCR_BASE       0xbf800000
#define LANAI_BCR_SIZE       0x00800000
#define LANAI_PCI_MEM_BASE   0xc0000000
#define LANAI_PCI_MEM_SIZE   0x3fe00000
#define LANAI_ROM_BASE       0xffe00000
#define LANAI_ROM_SIZE       0x00200000

#define LANAI_CFG_ADDR       0x0cf8
#define LANAI_CFG_DATA       0x0cfc
#define LANAI_INTACK         0xbffffff0
#define LANAI_RIOC_INTACK    0xbf801000
#define LANAI_ERROR_ADDR     0xbfffeff0

#define BCR_VENDOR_ID        0x00
#define BCR_DEVICE_ID        0x02
#define BCR_COMMAND          0x04
#define BCR_STATUS           0x06
#define BCR_REVISION         0x08
#define BCR_CLASS_CODE       0x0b
#define BCR_BUS_NUMBER       0x40
#define BCR_SUBORDINATE      0x41
#define BCR_DISCONNECT       0x42
#define BCR_SPECIAL_CYCLE    0x44
#define BCR_MEM_START        0x80
#define BCR_MEM_END          0x90
#define BCR_MEM_ENABLE       0xa0
#define BCR_MEM_TIMING1      0xa1
#define BCR_MEM_TIMING2      0xa2
#define BCR_MEM_MODE         0xa4
#define BCR_CACHE_STATUS     0xb1
#define BCR_RAS_WATCHDOG     0xb6
#define BCR_ERROR_ENABLE1    0xc0
#define BCR_ERROR_STATUS1    0xc1
#define BCR_CPU_ERROR_STATUS 0xc3
#define BCR_ERROR_ENABLE2    0xc4
#define BCR_ERROR_STATUS2    0xc5
#define BCR_PCI_ERROR_STATUS 0xc7
#define BCR_ERROR_ADDRESS    0xc8
#define BCR_REFRESH_DIVISOR  0xd0
#define BCR_CHIP_OPTIONS3    0xd4

static uint64_t lanai_access_mask(unsigned size)
{
    return size == 8 ? UINT64_MAX : MAKE_64BIT_MASK(0, size * 8);
}

static uint64_t lanai_pci_io_read(LanaiKauaiState *s, hwaddr addr,
                                  unsigned size)
{
    MemTxResult r = MEMTX_OK;
    uint64_t val = 0;

    switch (size) {
    case 1:
        val = address_space_ldub(&s->pci_io_as, addr,
                                 MEMTXATTRS_UNSPECIFIED, &r);
        break;
    case 2:
        val = address_space_lduw_le(&s->pci_io_as, addr,
                                    MEMTXATTRS_UNSPECIFIED, &r);
        break;
    case 4:
        val = address_space_ldl_le(&s->pci_io_as, addr,
                                   MEMTXATTRS_UNSPECIFIED, &r);
        break;
    default:
        return lanai_access_mask(size);
    }
    return r == MEMTX_OK ? val : lanai_access_mask(size);
}

static void lanai_pci_io_write(LanaiKauaiState *s, hwaddr addr,
                               uint64_t val, unsigned size)
{
    switch (size) {
    case 1:
        address_space_stb(&s->pci_io_as, addr, val,
                          MEMTXATTRS_UNSPECIFIED, NULL);
        break;
    case 2:
        address_space_stw_le(&s->pci_io_as, addr, val,
                             MEMTXATTRS_UNSPECIFIED, NULL);
        break;
    case 4:
        address_space_stl_le(&s->pci_io_as, addr, val,
                             MEMTXATTRS_UNSPECIFIED, NULL);
        break;
    default:
        break;
    }
}

static uint64_t lanai_pci_mem_read_be(LanaiKauaiState *s, hwaddr addr,
                                      unsigned size)
{
    MemTxResult r = MEMTX_OK;
    uint64_t val = 0;

    switch (size) {
    case 1:
        val = address_space_ldub(&s->pci_memory_as, addr,
                                 MEMTXATTRS_UNSPECIFIED, &r);
        break;
    case 2:
        val = address_space_lduw_be(&s->pci_memory_as, addr,
                                    MEMTXATTRS_UNSPECIFIED, &r);
        break;
    case 4:
        val = address_space_ldl_be(&s->pci_memory_as, addr,
                                   MEMTXATTRS_UNSPECIFIED, &r);
        break;
    default:
        return lanai_access_mask(size);
    }
    return r == MEMTX_OK ? val : lanai_access_mask(size);
}

static void lanai_pci_mem_write_be(LanaiKauaiState *s, hwaddr addr,
                                   uint64_t val, unsigned size)
{
    switch (size) {
    case 1:
        address_space_stb(&s->pci_memory_as, addr, val,
                          MEMTXATTRS_UNSPECIFIED, NULL);
        break;
    case 2:
        address_space_stw_be(&s->pci_memory_as, addr, val,
                             MEMTXATTRS_UNSPECIFIED, NULL);
        break;
    case 4:
        address_space_stl_be(&s->pci_memory_as, addr, val,
                             MEMTXATTRS_UNSPECIFIED, NULL);
        break;
    default:
        break;
    }
}

static void lanai_bcr_reset(LanaiKauaiState *s)
{
    memset(s->bcr, 0, sizeof(s->bcr));
    memset(s->direct, 0, sizeof(s->direct));

    /* PCI standard header and the reset values in IBM's table 10-2. */
    s->bcr[BCR_VENDOR_ID] = 0x14;
    s->bcr[BCR_VENDOR_ID + 1] = 0x10;
    s->bcr[BCR_DEVICE_ID] = 0x37;
    s->bcr[BCR_DEVICE_ID + 1] = 0x00;
    s->bcr[BCR_COMMAND] = 0x06;
    s->bcr[BCR_STATUS + 1] = 0x02;
    s->bcr[BCR_REVISION] = 0x02;
    s->bcr[BCR_CLASS_CODE] = 0x06;
    s->bcr[BCR_MEM_TIMING1] = 0x3f;
    s->bcr[BCR_MEM_TIMING2] = 0xae;
    memset(&s->bcr[BCR_MEM_MODE], 0x44, 4);
    s->bcr[BCR_CACHE_STATUS] = 0x43;
    s->bcr[BCR_RAS_WATCHDOG] = 0x53;
    /* Synchronous L2 SRAM; direct-attach ROM is the RIOC strapping mode. */
    s->bcr[BCR_CHIP_OPTIONS3] = 0x08;
    s->error_address = 0;
    s->l2_invalidations = 0;
    s->rom_locked = false;
}

static uint32_t lanai_bcr_read(LanaiKauaiState *s, unsigned index,
                               unsigned size)
{
    uint32_t val = 0;
    unsigned i;

    for (i = 0; i < size && index + i < sizeof(s->bcr); i++) {
        val |= (uint32_t)s->bcr[index + i] << (i * 8);
    }
    for (; i < size; i++) {
        val |= 0xffU << (i * 8);
    }
    return val;
}

static bool lanai_bcr_w1c(unsigned index)
{
    return index == BCR_STATUS || index == BCR_STATUS + 1 ||
           index == BCR_ERROR_STATUS1 || index == BCR_ERROR_STATUS2 ||
           index == BCR_PCI_ERROR_STATUS;
}

static uint8_t lanai_bcr_write_mask(unsigned index)
{
    if (index <= BCR_DEVICE_ID + 1 ||
        (index >= BCR_REVISION && index <= 0x0f) ||
        (index >= 0x3c && index <= BCR_SUBORDINATE) ||
        index == BCR_SPECIAL_CYCLE || index == BCR_SPECIAL_CYCLE + 1 ||
        index == BCR_CPU_ERROR_STATUS) {
        return 0;
    }
    if (index == BCR_COMMAND) {
        return 0x40; /* parity error response */
    }
    if (index == BCR_COMMAND + 1) {
        return 0x01; /* SERR# enable */
    }
    if (lanai_bcr_w1c(index)) {
        return 0;
    }
    if (index == BCR_CHIP_OPTIONS3) {
        return 0xbf; /* ROM location strap is read-only */
    }
    return 0xff;
}

static void lanai_bcr_write_byte(LanaiKauaiState *s, unsigned index,
                                 uint8_t val)
{
    uint8_t mask;

    if (index >= sizeof(s->bcr)) {
        return;
    }
    if (lanai_bcr_w1c(index)) {
        s->bcr[index] &= ~val;
        return;
    }
    mask = lanai_bcr_write_mask(index);
    s->bcr[index] = (s->bcr[index] & ~mask) | (val & mask);
}

static void lanai_bcr_write(LanaiKauaiState *s, unsigned index,
                            uint32_t val, unsigned size)
{
    unsigned i;

    for (i = 0; i < size; i++) {
        lanai_bcr_write_byte(s, index + i, (val >> (i * 8)) & 0xff);
    }
}

static uint32_t lanai_config_address_read(LanaiKauaiState *s, hwaddr addr,
                                          unsigned size)
{
    unsigned shift = (addr - LANAI_CFG_ADDR) * 8;
    uint32_t val = PCI_HOST_BRIDGE(s)->config_reg;

    if (size == 4) {
        return val;
    }
    return (val >> shift) & lanai_access_mask(size);
}

static void lanai_config_address_write(LanaiKauaiState *s, hwaddr addr,
                                       uint32_t val, unsigned size)
{
    PCIHostState *h = PCI_HOST_BRIDGE(s);
    unsigned shift = (addr - LANAI_CFG_ADDR) * 8;
    uint32_t mask = lanai_access_mask(size) << shift;

    if (size == 4) {
        h->config_reg = val;
    } else {
        h->config_reg = (h->config_reg & ~mask) |
                        ((val << shift) & mask);
    }
}

static uint32_t lanai_config_data_read(LanaiKauaiState *s, hwaddr addr,
                                       unsigned size)
{
    PCIHostState *h = PCI_HOST_BRIDGE(s);
    uint32_t config = h->config_reg;
    unsigned bus = (config >> 16) & 0xff;
    unsigned device = (config >> 11) & 0x1f;
    unsigned index = (config & 0xfc) | (addr & 3);

    if (!(config & (1U << 31))) {
        return lanai_access_mask(size);
    }
    if (bus == 0 && device == 0) {
        /* Bus 0, device 0 is the bridge's indexed BCR window. */
        return lanai_bcr_read(s, index, size);
    }
    /* pci_data_read() follows downstream buses when a bridge is present. */
    return pci_data_read(h->bus, config | (addr & 3), size);
}

static void lanai_config_data_write(LanaiKauaiState *s, hwaddr addr,
                                    uint32_t val, unsigned size)
{
    PCIHostState *h = PCI_HOST_BRIDGE(s);
    uint32_t config = h->config_reg;
    unsigned bus = (config >> 16) & 0xff;
    unsigned device = (config >> 11) & 0x1f;
    unsigned index = (config & 0xfc) | (addr & 3);

    if (!(config & (1U << 31))) {
        return;
    }
    if (bus == 0 && device == 0) {
        lanai_bcr_write(s, index, val, size);
        return;
    }
    pci_data_write(h->bus, config | (addr & 3), val, size);
}

static bool lanai_direct_register(hwaddr addr)
{
    switch (addr) {
    case 0x0092:
    case 0x0814:
    case 0x081c:
    case 0x0821:
    case 0x0840:
    case 0x0842:
    case 0x0843:
    case 0x0844:
    case 0x0850:
        return true;
    default:
        return false;
    }
}

static uint64_t lanai_low_read(void *opaque, hwaddr addr, unsigned size)
{
    LanaiKauaiState *s = opaque;
    uint64_t val = 0;
    unsigned i;

    if (addr == LANAI_CFG_ADDR && size == 4) {
        return lanai_config_address_read(s, addr, size);
    }
    if (addr >= LANAI_CFG_DATA && addr <= LANAI_CFG_DATA + 3) {
        return lanai_config_data_read(s, addr, size);
    }
    if (addr == 0x0092) {
        /* Port 92 is both latched here and visible on the PCI I/O bus. */
        return lanai_pci_io_read(s, addr, size);
    }
    if (lanai_direct_register(addr)) {
        for (i = 0; i < size && addr + i < sizeof(s->direct); i++) {
            val |= (uint64_t)s->direct[addr + i] << (i * 8);
        }
        return val;
    }
    return lanai_pci_io_read(s, addr, size);
}

static void lanai_low_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    LanaiKauaiState *s = opaque;
    unsigned i;

    if (addr == LANAI_CFG_ADDR && size == 4) {
        lanai_config_address_write(s, addr, val, size);
        return;
    }
    if (addr >= LANAI_CFG_DATA && addr <= LANAI_CFG_DATA + 3) {
        lanai_config_data_write(s, addr, val, size);
        return;
    }
    if (addr == 0x0092) {
        s->direct[addr] = val;
        lanai_pci_io_write(s, addr, val, size);
        return;
    }
    if (lanai_direct_register(addr)) {
        for (i = 0; i < size && addr + i < sizeof(s->direct); i++) {
            s->direct[addr + i] = (val >> (i * 8)) & 0xff;
        }
        if (addr == 0x0814) {
            s->l2_invalidations++;
        }
        return;
    }
    lanai_pci_io_write(s, addr, val, size);
}

static const MemoryRegionOps lanai_low_ops = {
    .read = lanai_low_read,
    .write = lanai_low_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.unaligned = true,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static uint32_t lanai_idsel_to_addr(hwaddr addr)
{
    uint32_t offset = addr & 0x007fffff;

    if (!(offset & 0x007ff800)) {
        return UINT32_MAX;
    }
    return ((ctz32(offset >> 11) + 1) << 11) | (offset & 0x7ff);
}

static uint64_t lanai_mmcfg_read(void *opaque, hwaddr addr, unsigned size)
{
    PCIBus *bus = opaque;
    uint32_t config = lanai_idsel_to_addr(addr);

    if (config == UINT32_MAX) {
        return lanai_access_mask(size);
    }
    return pci_data_read(bus, config, size);
}

static void lanai_mmcfg_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned size)
{
    PCIBus *bus = opaque;
    uint32_t config = lanai_idsel_to_addr(addr);

    if (config != UINT32_MAX) {
        pci_data_write(bus, config, val, size);
    }
}

static const MemoryRegionOps lanai_mmcfg_ops = {
    .read = lanai_mmcfg_read,
    .write = lanai_mmcfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static uint64_t lanai_bcr_window_read(void *opaque, hwaddr addr,
                                      unsigned size)
{
    LanaiKauaiState *s = opaque;
    hwaddr cpu_addr = LANAI_BCR_BASE + addr;

    if (cpu_addr == LANAI_INTACK || cpu_addr == LANAI_RIOC_INTACK) {
        if (s->iack_fn) {
            return s->iack_fn(s->iack_opaque);
        }
        return 0xff;
    }
    if (cpu_addr == LANAI_ERROR_ADDR && size == 4) {
        return s->error_address;
    }
    return lanai_access_mask(size);
}

static void lanai_bcr_window_write(void *opaque, hwaddr addr, uint64_t val,
                                   unsigned size)
{
    hwaddr cpu_addr = LANAI_BCR_BASE + addr;

    (void)opaque;
    if (cpu_addr == LANAI_ERROR_ADDR) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "lanai-kauai: system error address is read-only\n");
    } else if (cpu_addr != LANAI_INTACK && cpu_addr != LANAI_RIOC_INTACK) {
        qemu_log_mask(LOG_UNIMP, "lanai-kauai: unassigned BCR write %08x\n",
                      (uint32_t)cpu_addr);
    }
}

static const MemoryRegionOps lanai_bcr_window_ops = {
    .read = lanai_bcr_window_read,
    .write = lanai_bcr_window_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static uint64_t lanai_rom_read(void *opaque, hwaddr addr, unsigned size)
{
    LanaiKauaiState *s = opaque;

    return lanai_pci_mem_read_be(s, 0x3fe00000 + addr, size);
}

static void lanai_rom_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    LanaiKauaiState *s = opaque;

    if (addr == 0x1ffff1) {
        /* The lockout register is write-once and ignores its data. */
        s->rom_locked = true;
        return;
    }
    if (s->rom_locked) {
        s->bcr[BCR_ERROR_STATUS2] |= 1;
        return;
    }
    lanai_pci_mem_write_be(s, 0x3fe00000 + addr, val, size);
}

static const MemoryRegionOps lanai_rom_ops = {
    .read = lanai_rom_read,
    .write = lanai_rom_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static void lanai_set_irq(void *opaque, int irq_num, int level)
{
    LanaiKauaiState *s = opaque;

    if (irq_num >= 0 && irq_num < ARRAY_SIZE(s->irqs)) {
        qemu_set_irq(s->irqs[irq_num], level);
    }
}

static int lanai_map_irq(PCIDevice *pci_dev, int irq_num)
{
    /* Onboard PCnet (PCI device 1) uses SIC input LAN on root pin 0. */
    if (PCI_SLOT(pci_dev->devfn) == 1) {
        return 0;
    }
    return pci_swizzle(PCI_SLOT(pci_dev->devfn), irq_num);
}

void lanai_kauai_set_iack(LanaiKauaiState *s, LanaiKauaiIackFn fn,
                          void *opaque)
{
    s->iack_fn = fn;
    s->iack_opaque = opaque;
}

void lanai_kauai_target_abort(LanaiKauaiState *s)
{
    /* PCI status bit 12: target abort received while the bridge is master. */
    s->bcr[BCR_STATUS + 1] |= 0x10;
}

static void lanai_pcihost_realize(DeviceState *dev, Error **errp)
{
    LanaiKauaiState *s = LANAI_KAUAI_PCI_HOST_BRIDGE(dev);
    PCIHostState *h = PCI_HOST_BRIDGE(dev);
    MemoryRegion *sysmem = get_system_memory();
    Object *obj = OBJECT(dev);
    ram_addr_t ram_size;

    if (!s->ram) {
        error_setg(errp, "lanai-kauai: 'ram' link is not set");
        return;
    }
    ram_size = memory_region_size(s->ram);
    if (ram_size > 2 * GiB) {
        error_setg(errp, "lanai-kauai: at most 2 GiB of system memory");
        return;
    }

    lanai_bcr_reset(s);
    h->config_reg = 0;

    memory_region_init(&s->pci_io, obj, "lanai-pci-io", 4 * GiB);
    memory_region_init(&s->pci_memory, obj, "lanai-pci-memory", 4 * GiB);
    address_space_init(&s->pci_io_as, &s->pci_io, "lanai-pci-io");
    address_space_init(&s->pci_memory_as, &s->pci_memory, "lanai-pci-memory");

    memory_region_init_alias(&s->ram_window, obj, "lanai-system-memory",
                             s->ram, 0, ram_size);
    memory_region_add_subregion(sysmem, 0, &s->ram_window);

    memory_region_init_io(&s->low_io, obj, &lanai_low_ops, s,
                          "lanai-low-io", LANAI_LOW_SIZE);
    memory_region_add_subregion(sysmem, LANAI_LOW_BASE, &s->low_io);

    memory_region_init_alias(&s->high_io, obj, "lanai-high-pci-io",
                             &s->pci_io, 0x01000000, LANAI_HIGH_IO_SIZE);
    memory_region_add_subregion(sysmem, LANAI_HIGH_IO_BASE, &s->high_io);

    memory_region_init_alias(&s->pci_mem_window, obj, "lanai-pci-memory-window",
                             &s->pci_memory, 0, LANAI_PCI_MEM_SIZE);
    memory_region_add_subregion(sysmem, LANAI_PCI_MEM_BASE,
                                &s->pci_mem_window);

    memory_region_init_io(&s->bcr_window, obj, &lanai_bcr_window_ops, s,
                          "lanai-bcr-window", LANAI_BCR_SIZE);
    memory_region_add_subregion(sysmem, LANAI_BCR_BASE, &s->bcr_window);

    memory_region_init_io(&s->rom_window, obj, &lanai_rom_ops, s,
                          "lanai-rom-window", LANAI_ROM_SIZE);
    memory_region_add_subregion(sysmem, LANAI_ROM_BASE, &s->rom_window);

    /* PCI masters see system memory at PCI 0x80000000-0xffffffff. */
    memory_region_init_alias(&s->bm_ram, obj, "lanai-bus-master-memory",
                             s->ram, 0, ram_size);
    memory_region_add_subregion(&s->pci_memory, 0x80000000, &s->bm_ram);

    memory_region_init_io(&h->conf_mem, obj, &pci_host_conf_le_ops, h,
                          "pci-conf-idx", 4);
    memory_region_add_subregion(&s->pci_io, 0x0cf8, &h->conf_mem);
    memory_region_init_io(&h->data_mem, obj, &pci_host_data_le_ops, h,
                          "pci-conf-data", 4);
    memory_region_add_subregion(&s->pci_io, 0x0cfc, &h->data_mem);

    qdev_init_gpio_out(dev, s->irqs, ARRAY_SIZE(s->irqs));
    h->bus = pci_register_root_bus(dev, NULL, lanai_set_irq, lanai_map_irq,
                                   s, &s->pci_memory, &s->pci_io, 0, 4,
                                   TYPE_PCI_BUS);

    memory_region_init_io(&h->mmcfg, obj, &lanai_mmcfg_ops, h->bus,
                          "lanai-pci-mmcfg", LANAI_CONFIG_SIZE);
    memory_region_add_subregion(sysmem, LANAI_CONFIG_BASE, &h->mmcfg);

    pci_realize_and_unref(pci_new(PCI_DEVFN(0, 0),
                                  TYPE_LANAI_KAUAI_PCI_DEVICE),
                          h->bus, &error_fatal);
}

static const Property lanai_pcihost_properties[] = {
    DEFINE_PROP_LINK("ram", LanaiKauaiState, ram, TYPE_MEMORY_REGION,
                     MemoryRegion *),
};

static void lanai_pcihost_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = lanai_pcihost_realize;
    dc->fw_name = "pci";
    dc->user_creatable = false;
    device_class_set_props(dc, lanai_pcihost_properties);
}

static LanaiKauaiState *lanai_host_from_pci(PCIDevice *d)
{
    return LANAI_KAUAI_PCI_HOST_BRIDGE(pci_get_bus(d)->qbus.parent);
}

static uint32_t lanai_pci_config_read(PCIDevice *d, uint32_t addr, int len)
{
    LanaiKauaiState *s = lanai_host_from_pci(d);

    if (addr + len <= sizeof(s->bcr)) {
        return lanai_bcr_read(s, addr, len);
    }
    return pci_default_read_config(d, addr, len);
}

static void lanai_pci_config_write(PCIDevice *d, uint32_t addr,
                                   uint32_t val, int len)
{
    LanaiKauaiState *s = lanai_host_from_pci(d);

    if (addr + len <= sizeof(s->bcr)) {
        lanai_bcr_write(s, addr, val, len);
        memcpy(d->config + addr, s->bcr + addr, len);
        return;
    }
    pci_default_write_config(d, addr, val, len);
}

static void lanai_pci_reset(DeviceState *dev)
{
    PCIDevice *d = PCI_DEVICE(dev);
    LanaiKauaiState *s = lanai_host_from_pci(d);

    lanai_bcr_reset(s);
    memcpy(d->config, s->bcr, sizeof(s->bcr));
}

static void lanai_pci_realize(PCIDevice *d, Error **errp)
{
    LanaiKauaiState *s = lanai_host_from_pci(d);

    memset(d->wmask, 0, PCI_CONFIG_SPACE_SIZE);
    memset(d->w1cmask, 0, PCI_CONFIG_SPACE_SIZE);
    d->wmask[PCI_COMMAND] = 0xff;
    d->wmask[PCI_COMMAND + 1] = 0xff;
    d->w1cmask[PCI_STATUS] = 0xff;
    d->w1cmask[PCI_STATUS + 1] = 0xff;
    memcpy(d->config, s->bcr, sizeof(s->bcr));
}

static void lanai_pci_class_init(ObjectClass *klass, const void *data)
{
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);
    DeviceClass *dc = DEVICE_CLASS(klass);

    k->realize = lanai_pci_realize;
    k->config_read = lanai_pci_config_read;
    k->config_write = lanai_pci_config_write;
    k->vendor_id = PCI_VENDOR_ID_IBM;
    k->device_id = PCI_DEVICE_ID_IBM_82660;
    k->revision = 0x02;
    k->class_id = PCI_CLASS_BRIDGE_HOST;
    device_class_set_legacy_reset(dc, lanai_pci_reset);
    dc->desc = "IBM 27-82660 Lanai/Kauai PCI bridge";
    dc->user_creatable = false;
}

static const TypeInfo lanai_kauai_types[] = {
    {
        .name = TYPE_LANAI_KAUAI_PCI_HOST_BRIDGE,
        .parent = TYPE_PCI_HOST_BRIDGE,
        .instance_size = sizeof(LanaiKauaiState),
        .class_init = lanai_pcihost_class_init,
    },
    {
        .name = TYPE_LANAI_KAUAI_PCI_DEVICE,
        .parent = TYPE_PCI_DEVICE,
        .instance_size = sizeof(PCIDevice),
        .class_init = lanai_pci_class_init,
        .interfaces = (const InterfaceInfo[]) {
            { INTERFACE_CONVENTIONAL_PCI_DEVICE },
            { },
        },
    },
};

DEFINE_TYPES(lanai_kauai_types)
