/*
 * Intel i960 CPU definitions.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef I960_CPU_H
#define I960_CPU_H

#include "cpu-qom.h"
#include "exec/cpu-common.h"

#define CPU_RESOLVING_TYPE TYPE_I960_CPU

#define I960_MAX_FRAMES 16

typedef struct CPUArchState {
    uint32_t r[16];                 /* current local register frame */
    uint32_t g[16];                 /* global registers */
    uint32_t saved_r[I960_MAX_FRAMES][16];
    uint32_t frame_depth;
    uint32_t ip;                    /* instruction pointer */
    uint32_t ac;                    /* arithmetic controls */
    uint32_t pc;                    /* process controls */
    uint32_t tc;                    /* trace controls */
    uint32_t icr;                   /* interrupt control register */
    uint32_t sat;                   /* system address table pointer */
    uint32_t prcb;                  /* process control block pointer */
    uint32_t irq_level[4];

    struct {} end_reset_fields;
} CPUI960State;

struct ArchCPU {
    CPUState parent_obj;
    CPUI960State env;
};

struct I960CPUClass {
    CPUClass parent_class;
    DeviceRealize parent_realize;
    ResettablePhases parent_phases;
};

void i960_translate_init(void);
void i960_translate_code(CPUState *cs, TranslationBlock *tb,
                         int *max_insns, vaddr pc, void *host_pc);
void i960_cpu_dump_state(CPUState *cs, FILE *f, int flags);
bool i960_cpu_tlb_fill(CPUState *cs, vaddr addr, int size,
                       MMUAccessType access_type, int mmu_idx,
                       bool probe, uintptr_t retaddr);
int i960_cpu_gdb_read_register(CPUState *cs, GByteArray *buf, int reg);
int i960_cpu_gdb_write_register(CPUState *cs, uint8_t *buf, int reg);

#endif
