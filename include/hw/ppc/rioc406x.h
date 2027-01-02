/*
 * Creative Electronic Systems RIOC 406x board
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_PPC_RIOC406X_H
#define HW_PPC_RIOC406X_H

#include "hw/core/sysbus.h"
#include "system/memory.h"

#define TYPE_RIOC406X_SIC "rioc406x-sic"
OBJECT_DECLARE_SIMPLE_TYPE(RiocSicState, RIOC406X_SIC)
#define RIOC_SIC(obj) RIOC406X_SIC(obj)

/* Input numbers are also the anonymous GPIO numbers of the SIC device. */
enum RiocSicSource {
    RIOC_SIC_FIFO0_EMPTY = 0,
    RIOC_SIC_FIFO1_EMPTY,
    RIOC_SIC_FIFO2_EMPTY,
    RIOC_SIC_FIFO3_EMPTY,
    RIOC_SIC_FIFO4_EMPTY,
    RIOC_SIC_FIFO5_EMPTY,
    RIOC_SIC_FIFO6_EMPTY,
    RIOC_SIC_FIFO7_EMPTY,
    RIOC_SIC_FIFO0_FULL,
    RIOC_SIC_FIFO1_FULL,
    RIOC_SIC_FIFO2_FULL,
    RIOC_SIC_FIFO3_FULL,
    RIOC_SIC_FIFO4_FULL,
    RIOC_SIC_FIFO5_FULL,
    RIOC_SIC_FIFO6_FULL,
    RIOC_SIC_FIFO7_FULL,
    RIOC_SIC_LAN,
    RIOC_SIC_PMC2,
    RIOC_SIC_PCIEXT0,
    RIOC_SIC_SERIAL1,
    RIOC_SIC_SERIAL0,
    RIOC_SIC_ZCIO,
    RIOC_SIC_MASABO,
    RIOC_SIC_PLX_INTO,
    RIOC_SIC_PCIEXT1,
    RIOC_SIC_CPCI_ENUM,
    RIOC_SIC_INT_A,
    RIOC_SIC_INT_B,
    RIOC_SIC_INT_C,
    RIOC_SIC_INT_D,
    RIOC_SIC_CPCI_DEG,
    RIOC_SIC_CPCI_FAL,
    RIOC_SIC_PCI_SERR,
    RIOC_SIC_PLX_SERR,
    RIOC_SIC_PMC1,
    RIOC_SIC_RTC,
    RIOC_SIC_SOURCE_COUNT
};

#define RIOC_SIC_IRQ_INT  0
#define RIOC_SIC_IRQ_NMI  1

struct RiocSicState {
    SysBusDevice parent_obj;

    /* PCI I/O windows: IACK programming and the 1 KiB register file. */
    MemoryRegion iack;
    MemoryRegion regs;

    /* Word storage for the register file; implemented registers use byte 0. */
    uint32_t storage[0x400 / 4];
    uint8_t input[RIOC_SIC_SOURCE_COUNT];
    bool latched[RIOC_SIC_SOURCE_COUNT];
    uint8_t csr;

    qemu_irq output[2];
    uint8_t mask_level;
    bool update_mask_on_iack;
};

void rioc_sic_set_input(RiocSicState *s, enum RiocSicSource source, int level);
void rioc_sic_set_mask(RiocSicState *s, uint8_t level, bool update_on_iack);
uint8_t rioc_sic_iack(RiocSicState *s);

#endif /* HW_PPC_RIOC406X_H */
