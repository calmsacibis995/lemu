/*
 * m68k: give the delay loops of a guest the speed of its real CPU
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/*
 * The 68030 kernels of NEWS-OS measure their CPU at boot: they run the loop
 * of their DELAY() a million times and divide by the milliseconds that
 * passed. TCG runs the loop in less than a tick of the clock, and the kernel
 * dies of a division by zero. All its later delays depend on the result too.
 *
 * The ROM and the boot programs of the NeXT wait for the disk the same way:
 * a thousand times 10000 rounds are 4 seconds there and 11 ms here, and
 * with a slow disk on the host the boot fails ("sc: Didn't complete").
 *
 * So the translator finds such a loop (gen_delay_loop()), which does nothing
 * but count a register down, and calls helper_delay_loop() in each round.
 * The helper takes as many rounds off the register as the real CPU, at
 * delay_loop_hz, had done since the round before. The loop stays a loop:
 * interrupts come in as always. target/mips/tcg/delay_loop.c is the same for
 * the R3000 models.
 */

#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "cpu.h"
#include "exec/helper-proto.h"

/* After such a gap this is another loop, or the host was busy elsewhere */
#define DELAY_LOOP_GAP_NS   SCALE_MS

/*
 * count is the rounds left before the one at pc, which takes one off it and
 * lasts some cycles. Return what the count shall be instead.
 */
uint32_t HELPER(delay_loop)(CPUM68KState *env, uint32_t count, uint32_t pc,
                            uint32_t cycles)
{
    M68kCPU *cpu = env_archcpu(env);
    int64_t round = cycles * NANOSECONDS_PER_SECOND / cpu->delay_loop_hz;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t n = (int32_t)count;
    int64_t done;

    if (cpu->delay_loop_pc != pc ||
        now - cpu->delay_loop_last > DELAY_LOOP_GAP_NS) {
        cpu->delay_loop_pc = pc;
        cpu->delay_loop_last = now;
    }
    if (n <= 0) {
        return count;
    }
    done = (now - cpu->delay_loop_last) / round;
    cpu->delay_loop_last += done * round;
    /* the loop itself takes one off */
    n = n + 1 - done;
    if (n <= 1) {
        cpu->delay_loop_pc = 0;
        n = 1;
    }
    return n;
}
