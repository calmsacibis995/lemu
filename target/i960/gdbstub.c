/*
 * i960 gdbstub support.
 *
 * Register numbers: 0-15 local r0-r15, 16-31 global g0-g15, 32 IP, 33 AC.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "gdbstub/helpers.h"
#include "cpu.h"

int i960_cpu_gdb_read_register(CPUState *cs, GByteArray *mem_buf, int n)
{
    CPUI960State *env = cpu_env(cs);

    if (n >= 0 && n < 16) {
        return gdb_get_reg32(mem_buf, env->r[n]);
    } else if (n >= 16 && n < 32) {
        return gdb_get_reg32(mem_buf, env->g[n - 16]);
    } else if (n == 32) {
        return gdb_get_reg32(mem_buf, env->ip);
    } else if (n == 33) {
        return gdb_get_reg32(mem_buf, env->ac);
    }
    return 0;
}

int i960_cpu_gdb_write_register(CPUState *cs, uint8_t *mem_buf, int n)
{
    CPUI960State *env = cpu_env(cs);
    uint32_t v = ldl_le_p(mem_buf);

    if (n >= 0 && n < 16) {
        env->r[n] = v;
        return 4;
    } else if (n >= 16 && n < 32) {
        env->g[n - 16] = v;
        return 4;
    } else if (n == 32) {
        env->ip = v;
        return 4;
    } else if (n == 33) {
        env->ac = v;
        return 4;
    }
    return 0;
}
