/*
 * The exceptions that stop a CPU, for the MCP debug tools
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef EXEC_EXCP_WATCH_H
#define EXEC_EXCP_WATCH_H

#include "accel/tcg/cpu-ops.h"
#include "exec/vaddr.h"
#include "hw/core/cpu.h"

#define CPU_EXCP_WATCH_MAX      32      /* numbers in a list */

/*
 * Which exceptions stop the VM right after the CPU takes them, at the
 * first instruction of the guest's handler.  The numbers are the
 * CPU's exception_index.  Set with the CPU stopped, and read by the
 * CPU's own thread, which notes there the exception it stops for.
 */
typedef struct CPUExcpWatch CPUExcpWatch;
struct CPUExcpWatch {
    int n_only;                 /* only these, if any */
    int32_t only[CPU_EXCP_WATCH_MAX];
    int n_skip;                 /* never these */
    int32_t skip[CPU_EXCP_WATCH_MAX];
    bool interrupts;            /* the ones devices raise, too */

    /*
     * Called by the CPU's own thread for an exception that matches,
     * before the CPU goes to the handler: the one at @pc can still be
     * read the way the CPU saw it, which a handler with another address
     * space (or none) can't.  The BQL may be held or not.
     */
    void (*before)(CPUState *cpu, CPUExcpWatch *w, vaddr pc);
    void *opaque;

    bool hit;                   /* it stopped for one, as below */
    bool interrupt;             /* from a device */
    int32_t number;
    vaddr from;                 /* the instruction that took it */
    vaddr to;                   /* where the CPU went */
};

/*
 * Whether the CPU takes exception @excp in the guest: some targets use
 * numbers of their own for what is none, such as m68k's RTE
 */
static inline bool cpu_excp_is_guest(CPUState *cpu, int32_t excp)
{
    int32_t limit = cpu->cc->tcg_ops->excp_limit;

    return !limit || excp < limit;
}

/* Whether exception @excp stops the CPU */
static inline bool cpu_excp_watch_match(const CPUExcpWatch *w, int32_t excp)
{
    int i;

    for (i = 0; i < w->n_skip; i++) {
        if (w->skip[i] == excp) {
            return false;
        }
    }
    for (i = 0; i < w->n_only; i++) {
        if (w->only[i] == excp) {
            return true;
        }
    }
    return !w->n_only;
}

/* Note that @cpu, now in the handler, stops for exception @excp */
static inline void cpu_excp_watch_hit(CPUState *cpu, CPUExcpWatch *w,
                                      int32_t excp, bool interrupt,
                                      vaddr from)
{
    w->number = excp;
    w->interrupt = interrupt;
    w->from = from;
    w->to = cpu->cc->get_pc(cpu);
    w->hit = true;
}

#endif
