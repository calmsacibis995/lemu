/*
 * IBM 27-82660 Lanai/Kauai PowerPC to PCI bridge
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_PCI_HOST_LANAI_KAUAI_H
#define HW_PCI_HOST_LANAI_KAUAI_H

#include "hw/pci/pci_host.h"
#include "system/address-spaces.h"
#include "system/memory.h"

#define TYPE_LANAI_KAUAI_PCI_HOST_BRIDGE "lanai-kauai-pcihost"
#define TYPE_LANAI_KAUAI_PCI_DEVICE "lanai-kauai"

OBJECT_DECLARE_SIMPLE_TYPE(LanaiKauaiState, LANAI_KAUAI_PCI_HOST_BRIDGE)

typedef uint8_t (*LanaiKauaiIackFn)(void *opaque);

struct LanaiKauaiState {
    PCIHostState parent_obj;

    MemoryRegion *ram;

    /* PCI bus address spaces.  The CPU windows below alias these regions. */
    MemoryRegion pci_io;
    MemoryRegion pci_memory;
    AddressSpace pci_io_as;
    AddressSpace pci_memory_as;

    /* CPU bus windows implemented by the bridge. */
    MemoryRegion ram_window;
    MemoryRegion low_io;
    MemoryRegion high_io;
    MemoryRegion pci_mem_window;
    MemoryRegion bcr_window;
    MemoryRegion rom_window;
    MemoryRegion bm_ram;

    qemu_irq irqs[4];

    /* The board connects the SIC 6351 interrupt acknowledge port here. */
    LanaiKauaiIackFn iack_fn;
    void *iack_opaque;

    /* Indexed bridge control registers (BCRs). */
    uint8_t bcr[256];
    uint8_t direct[0x1000];
    uint32_t error_address;
    uint64_t l2_invalidations;
    bool rom_locked;
};

void lanai_kauai_set_iack(LanaiKauaiState *s, LanaiKauaiIackFn fn,
                          void *opaque);
void lanai_kauai_target_abort(LanaiKauaiState *s);

#endif /* HW_PCI_HOST_LANAI_KAUAI_H */
