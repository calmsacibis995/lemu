/*
 * Intel i960 instruction interpreter.
 *
 * This is a compact interpreter for the 80960KB (Kx) integer instruction
 * set.  It executes one instruction at a time, keeps local register
 * frames in a host side cache, and uses a flat 32-bit address space.
 * Floating point, the MMU of later i960 variants, and the full fault and
 * interrupt model are not implemented.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "cpu.h"
#include "exec/helper-proto.h"
#include "accel/tcg/cpu-ldst.h"
#include "accel/tcg/getpc.h"

static uint32_t get_reg(CPUI960State *env, unsigned n)
{
    n &= 31;
    return n < 16 ? env->r[n] : env->g[n - 16];
}

static void set_reg(CPUI960State *env, unsigned n, uint32_t v)
{
    n &= 31;
    if (n < 16) {
        env->r[n] = v;
    } else {
        env->g[n - 16] = v;
    }
}

static uint32_t get_src1(CPUI960State *env, uint32_t insn)
{
    unsigned n = insn & 31;

    return (insn & (1u << 11)) ? n : get_reg(env, n);
}

static uint32_t get_src2(CPUI960State *env, uint32_t insn)
{
    unsigned n = (insn >> 14) & 31;

    return (insn & (1u << 12)) ? n : get_reg(env, n);
}

static uint32_t get_cobr_src1(CPUI960State *env, uint32_t insn)
{
    unsigned n = (insn >> 19) & 31;

    return (insn & (1u << 13)) ? n : get_reg(env, n);
}

static uint32_t dst_reg(uint32_t insn)
{
    return (insn >> 19) & 31;
}

static uint32_t sign_extend(uint32_t v, int bits)
{
    uint32_t m = 1u << (bits - 1);

    return (v ^ m) - m;
}

static uint32_t read_mem(CPUI960State *env, uint32_t addr, unsigned size,
                         uintptr_t ra)
{
    switch (size) {
    case 1:
        return cpu_ldub_data_ra(env, addr, ra);
    case 2:
        return cpu_lduw_le_data_ra(env, addr, ra);
    case 4:
        return cpu_ldl_le_data_ra(env, addr, ra);
    default:
        return 0;
    }
}

static void write_mem(CPUI960State *env, uint32_t addr, unsigned size,
                      uint32_t val, uintptr_t ra)
{
    switch (size) {
    case 1:
        cpu_stb_data_ra(env, addr, val, ra);
        break;
    case 2:
        cpu_stw_le_data_ra(env, addr, val, ra);
        break;
    case 4:
        cpu_stl_le_data_ra(env, addr, val, ra);
        break;
    default:
        break;
    }
}

static void set_cc(CPUI960State *env, unsigned cc)
{
    env->ac = (env->ac & ~7u) | (cc & 7u);
}

static void cmp_values(CPUI960State *env, uint32_t a, uint32_t b, bool sign)
{
    if (sign) {
        int32_t sa = (int32_t)a, sb = (int32_t)b;
        set_cc(env, sa < sb ? 4 : sa == sb ? 2 : 1);
    } else {
        set_cc(env, a < b ? 4 : a == b ? 2 : 1);
    }
}

static void concmp_values(CPUI960State *env, uint32_t a, uint32_t b,
                         bool sign)
{
    bool le = sign ? (int32_t)a <= (int32_t)b : a <= b;

    set_cc(env, le ? 2 : 1);
}

static bool cond_true(CPUI960State *env, unsigned mask)
{
    unsigned cc = env->ac & 7;

    if (mask == 0) {
        return cc == 0;
    }
    return (cc & mask) != 0;
}

static uint32_t do_call(CPUI960State *env, uint32_t target,
                        uint32_t return_ip)
{
    uint32_t old_sp = env->r[1];
    uint32_t old_fp = env->g[15];
    uint32_t fp;

    env->r[2] = return_ip;       /* RIP in the caller's frame */
    if (env->frame_depth < I960_MAX_FRAMES) {
        memcpy(env->saved_r[env->frame_depth], env->r, sizeof(env->r));
    } else {
        qemu_log_mask(LOG_UNIMP, "i960: local register frame overflow at "
                      "0x%08x\n", env->ip);
    }
    env->frame_depth++;

    memset(env->r, 0, sizeof(env->r));
    env->r[0] = old_fp & ~7u;    /* PFP: previous frame pointer */
    fp = (old_sp + 63u) & ~63u;
    env->r[1] = fp + 64u;        /* SP for the new frame */
    env->g[15] = fp;             /* FP points at the new frame */
    return target;
}

static uint32_t do_ret(CPUI960State *env)
{
    uint32_t pfp = env->r[0];

    if (env->frame_depth == 0) {
        qemu_log_mask(LOG_UNIMP, "i960: ret with empty frame cache at "
                      "0x%08x\n", env->ip);
        return env->ip + 4;
    }
    env->frame_depth--;
    env->g[15] = pfp & ~0x3fu;
    memcpy(env->r, env->saved_r[env->frame_depth], sizeof(env->r));
    return env->r[2];
}

static uint32_t get_ea(CPUI960State *env, uint32_t insn, uintptr_t ra,
                       unsigned *len)
{
    unsigned abase = (insn >> 14) & 31;

    if (!(insn & 0x1000)) {     /* MEMA */
        uint32_t offset = insn & 0x1fff;

        *len = 4;
        if (insn & 0x2000) {
            return get_reg(env, abase) + offset;
        }
        return offset;
    } else {                    /* MEMB */
        unsigned mode = (insn >> 10) & 0xf;
        unsigned scale = (insn >> 7) & 7;
        unsigned index = insn & 31;
        uint32_t disp = 0;
        bool has_disp = (mode == 5 || mode >= 12);

        if (has_disp) {
            disp = read_mem(env, env->ip + 4, 4, ra);
            *len = 8;
        } else {
            *len = 4;
        }

        switch (mode) {
        case 4:
            return get_reg(env, abase);
        case 5:
            return env->ip + 8 + disp;
        case 7:
            return get_reg(env, abase) +
                   (get_reg(env, index) << scale);
        case 12:
            return disp;
        case 13:
            return get_reg(env, abase) + disp;
        case 14:
            return (get_reg(env, index) << scale) + disp;
        case 15:
            return get_reg(env, abase) +
                   (get_reg(env, index) << scale) + disp;
        default:
            qemu_log_mask(LOG_UNIMP, "i960: unimplemented MEMB mode %u at "
                          "0x%08x\n", mode, env->ip);
            return 0;
        }
    }
}

static void exec_register(CPUI960State *env, uint32_t insn)
{
    unsigned code = ((insn >> 24) << 4) | ((insn >> 7) & 0xf);
    unsigned dst = dst_reg(insn);
    uint32_t t1, t2, res;

    switch (code) {
    case 0x580: /* notbit */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 ^ (1u << (t1 & 31)));
        break;
    case 0x581: /* and */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 & t1);
        break;
    case 0x582: /* andnot */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 & ~t1);
        break;
    case 0x583: /* setbit */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 | (1u << (t1 & 31)));
        break;
    case 0x584: /* notand */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, ~t2 & t1);
        break;
    case 0x586: /* xor */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 ^ t1);
        break;
    case 0x587: /* or */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 | t1);
        break;
    case 0x588: /* nor */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, ~t2 & ~t1);
        break;
    case 0x589: /* xnor */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, ~(t2 ^ t1));
        break;
    case 0x58a: /* not */
        set_reg(env, dst, ~get_src1(env, insn));
        break;
    case 0x58b: /* ornot */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 | ~t1);
        break;
    case 0x58c: /* clrbit */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 & ~(1u << (t1 & 31)));
        break;
    case 0x58d: /* notor */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, ~t2 | t1);
        break;
    case 0x58e: /* nand */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, ~t2 | ~t1);
        break;
    case 0x58f: /* alterbit */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        if (env->ac & 2) {
            set_reg(env, dst, t2 | (1u << (t1 & 31)));
        } else {
            set_reg(env, dst, t2 & ~(1u << (t1 & 31)));
        }
        break;

    case 0x590: /* addo */
    case 0x591: /* addi */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 + t1);
        break;
    case 0x592: /* subo */
    case 0x593: /* subi */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 - t1);
        break;

    case 0x598: /* shro */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t1 >= 32 ? 0 : t2 >> t1);
        break;
    case 0x59a: /* shrdi */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        if (t1 >= 32) {
            set_reg(env, dst, 0);
        } else if ((int32_t)t2 < 0) {
            if (t2 & ((1u << t1) - 1)) {
                set_reg(env, dst, (uint32_t)(((int32_t)t2 >> t1) + 1));
            } else {
                set_reg(env, dst, (uint32_t)((int32_t)t2 >> t1));
            }
        } else {
            set_reg(env, dst, t2 >> t1);
        }
        break;
    case 0x59b: /* shri */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        if (t1 >= 32) {
            set_reg(env, dst, (int32_t)t2 < 0 ? ~0u : 0);
        } else {
            set_reg(env, dst, (uint32_t)((int32_t)t2 >> t1));
        }
        break;
    case 0x59c: /* shlo */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t1 >= 32 ? 0 : t2 << t1);
        break;
    case 0x59d: /* rotate */
        t1 = get_src1(env, insn) & 31;
        t2 = get_src2(env, insn);
        set_reg(env, dst, t1 ? ((t2 << t1) | (t2 >> (32 - t1))) : t2);
        break;
    case 0x59e: /* shli */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t1 >= 32 ? 0 : t2 << t1);
        break;

    case 0x5a0: /* cmpo */
        cmp_values(env, get_src1(env, insn), get_src2(env, insn), false);
        break;
    case 0x5a1: /* cmpi */
        cmp_values(env, get_src1(env, insn), get_src2(env, insn), true);
        break;
    case 0x5a2: /* concmpo */
        if (!(env->ac & 4)) {
            concmp_values(env, get_src1(env, insn), get_src2(env, insn), false);
        }
        break;
    case 0x5a3: /* concmpi */
        if (!(env->ac & 4)) {
            concmp_values(env, get_src1(env, insn), get_src2(env, insn), true);
        }
        break;
    case 0x5a4: /* cmpinco */
        t2 = get_src2(env, insn);
        cmp_values(env, get_src1(env, insn), t2, false);
        set_reg(env, dst, t2 + 1);
        break;
    case 0x5a5: /* cmpinci */
        t2 = get_src2(env, insn);
        cmp_values(env, get_src1(env, insn), t2, true);
        set_reg(env, dst, t2 + 1);
        break;
    case 0x5a6: /* cmpdeco */
        t2 = get_src2(env, insn);
        cmp_values(env, get_src1(env, insn), t2, false);
        set_reg(env, dst, t2 - 1);
        break;
    case 0x5a7: /* cmpdeci */
        t2 = get_src2(env, insn);
        cmp_values(env, get_src1(env, insn), t2, true);
        set_reg(env, dst, t2 - 1);
        break;
    case 0x5ae: /* chkbit */
        t1 = get_src1(env, insn) & 31;
        t2 = get_src2(env, insn);
        set_cc(env, (t2 & (1u << t1)) ? 2 : 0);
        break;
    case 0x5ac: /* scanbyte */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        if ((t1 & 0xff000000) == (t2 & 0xff000000) ||
            (t1 & 0x00ff0000) == (t2 & 0x00ff0000) ||
            (t1 & 0x0000ff00) == (t2 & 0x0000ff00) ||
            (t1 & 0x000000ff) == (t2 & 0x000000ff)) {
            set_cc(env, 2);
        } else {
            set_cc(env, 0);
        }
        break;

    case 0x5b0: { /* addc */
        uint64_t sum;

        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        res = t2 + t1 + ((env->ac >> 1) & 1);
        sum = (uint64_t)t2 + t1 + ((env->ac >> 1) & 1);
        env->ac &= ~3u;
        env->ac |= (sum >> 32) ? 2 : 0;
        env->ac |= ((res ^ t1) & (res ^ t2) & 0x80000000u) ? 1 : 0;
        set_reg(env, dst, res);
        break;
    }
    case 0x5b2: { /* subc */
        uint64_t sum;

        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        sum = (uint64_t)t2 + (uint32_t)~t1 + ((env->ac >> 1) & 1);
        res = (uint32_t)sum;
        env->ac &= ~7u;
        env->ac |= (sum >> 32) ? 2 : 0;
        env->ac |= ((t2 ^ t1) & (t2 ^ res) & 0x80000000u) ? 1 : 0;
        set_reg(env, dst, res);
        break;
    }

    case 0x5cc: /* mov */
        set_reg(env, dst, get_src1(env, insn));
        break;

    default:
        qemu_log_mask(LOG_UNIMP, "i960: unimplemented register opcode "
                      "0x%03x at 0x%08x (insn 0x%08x)\n",
                      code, env->ip, insn);
        break;
    }
}

static void exec_compare_branch(CPUI960State *env, uint32_t insn)
{
    unsigned op = (insn >> 24) & 0xff;
    uint32_t next = env->ip + 4;
    uint32_t target = next + sign_extend(insn & 0x1ffc, 13);
    uint32_t c1, c2;
    unsigned dst;
    bool taken = false;

    switch (op) {
    case 0x20 ... 0x27: /* test */
        dst = dst_reg(insn);
        if (op == 0x20) {
            set_reg(env, dst, (env->ac & 7) == 0);
        } else {
            set_reg(env, dst, (env->ac & (op & 7)) != 0);
        }
        env->ip = next;
        return;
    case 0x30: /* bbc */
    case 0x37: /* bbs */
        c1 = get_cobr_src1(env, insn) & 31;
        c2 = get_reg(env, (insn >> 14) & 31);
        if (op == 0x30) {
            taken = (c2 & (1u << c1)) == 0;
        } else {
            taken = (c2 & (1u << c1)) != 0;
        }
        set_cc(env, taken ? 2 : 0);
        break;
    default:
        c1 = get_cobr_src1(env, insn);
        c2 = get_reg(env, (insn >> 14) & 31);
        if (op >= 0x31 && op <= 0x36) {
            cmp_values(env, c1, c2, false);
        } else if (op == 0x38 || (op >= 0x39 && op <= 0x3f)) {
            cmp_values(env, c1, c2, true);
        } else {
            qemu_log_mask(LOG_UNIMP, "i960: unimplemented COBR opcode "
                          "0x%02x at 0x%08x\n", op, env->ip);
            env->ip = next;
            return;
        }
        if (op == 0x38) {
            taken = (env->ac & 7) == 0;
        } else {
            taken = cond_true(env, op & 7);
        }
        break;
    }

    env->ip = taken ? target : next;
}

static uint32_t exec_memory(CPUI960State *env, uint32_t insn, uintptr_t ra)
{
    unsigned op = (insn >> 24) & 0xff;
    unsigned dst = dst_reg(insn);
    unsigned len;
    uint32_t ea = get_ea(env, insn, ra, &len);
    int i, n;

    switch (op) {
    case 0x80: /* ldob */
        set_reg(env, dst, read_mem(env, ea, 1, ra));
        break;
    case 0xc0: /* ldib */
        set_reg(env, dst, (uint32_t)(int32_t)(int8_t)
                read_mem(env, ea, 1, ra));
        break;
    case 0x88: /* ldos */
        set_reg(env, dst, read_mem(env, ea, 2, ra));
        break;
    case 0xc8: /* ldis */
        set_reg(env, dst, (uint32_t)(int32_t)(int16_t)
                read_mem(env, ea, 2, ra));
        break;
    case 0x90: /* ld */
        set_reg(env, dst, read_mem(env, ea, 4, ra));
        break;
    case 0x98: /* ldl */
        for (i = 0, n = 2; i < n; i++) {
            set_reg(env, dst + i, read_mem(env, ea + i * 4, 4, ra));
        }
        break;
    case 0xa0: /* ldt */
        for (i = 0, n = 3; i < n; i++) {
            set_reg(env, dst + i, read_mem(env, ea + i * 4, 4, ra));
        }
        break;
    case 0xb0: /* ldq */
        for (i = 0, n = 4; i < n; i++) {
            set_reg(env, dst + i, read_mem(env, ea + i * 4, 4, ra));
        }
        break;

    case 0x82: /* stob */
    case 0xc2: /* stib */
        write_mem(env, ea, 1, get_reg(env, dst), ra);
        break;
    case 0x8a: /* stos */
    case 0xca: /* stis */
        write_mem(env, ea, 2, get_reg(env, dst), ra);
        break;
    case 0x92: /* st */
        write_mem(env, ea, 4, get_reg(env, dst), ra);
        break;
    case 0x9a: /* stl */
        for (i = 0, n = 2; i < n; i++) {
            write_mem(env, ea + i * 4, 4, get_reg(env, dst + i), ra);
        }
        break;
    case 0xa2: /* stt */
        for (i = 0, n = 3; i < n; i++) {
            write_mem(env, ea + i * 4, 4, get_reg(env, dst + i), ra);
        }
        break;
    case 0xb2: /* stq */
        for (i = 0, n = 4; i < n; i++) {
            write_mem(env, ea + i * 4, 4, get_reg(env, dst + i), ra);
        }
        break;

    case 0x8c: /* lda */
        set_reg(env, dst, ea);
        break;
    case 0x84: /* bx */
        return ea;
    case 0x85: /* balx */
        set_reg(env, dst, env->ip + len);
        return ea;
    case 0x86: /* callx */
        return do_call(env, ea, env->ip + len);
    default:
        qemu_log_mask(LOG_UNIMP, "i960: unimplemented MEM opcode 0x%02x "
                      "at 0x%08x\n", op, env->ip);
        break;
    }
    return env->ip + len;
}

static uint32_t exec_ctrl(CPUI960State *env, uint32_t insn)
{
    unsigned op = (insn >> 24) & 0xff;
    uint32_t target = env->ip + sign_extend(insn & 0x00fffffc, 24);
    uint32_t next = env->ip + 4;

    switch (op) {
    case 0x08: /* b */
        return target;
    case 0x09: /* call */
        return do_call(env, target, env->ip + 4);
    case 0x0a: /* ret */
        return do_ret(env);
    case 0x0b: /* bal */
        env->g[14] = env->ip + 4;
        return target;
    case 0x10 ... 0x17: { /* branch if condition */
        unsigned mask = op & 7;

        if (cond_true(env, mask)) {
            return target;
        }
        return next;
    }
    case 0x18 ... 0x1f: /* fault if condition */
        if (cond_true(env, op & 7)) {
            qemu_log_mask(LOG_UNIMP, "i960: fault-if taken at 0x%08x\n",
                          env->ip);
        }
        return next;
    default:
        qemu_log_mask(LOG_UNIMP, "i960: unimplemented CTRL opcode 0x%02x "
                      "at 0x%08x\n", op, env->ip);
        return next;
    }
}

static uint32_t exec_special(CPUI960State *env, uint32_t insn, uintptr_t ra)
{
    unsigned code = ((insn >> 24) << 4) | ((insn >> 7) & 0xf);
    unsigned dst = dst_reg(insn);
    uint32_t t1, t2, res;

    switch (code) {
    case 0x5dc: /* movl */
    case 0x5ec: /* movt */
    case 0x5fc: /* movq */ {
        int n = code == 0x5dc ? 2 : code == 0x5ec ? 3 : 4;
        unsigned db = dst & ~(unsigned)(n - 1);
        unsigned sb = (insn & 31) & ~(unsigned)(n - 1);

        if (insn & (1u << 11)) {
            for (int i = 0; i < n; i++) {
                set_reg(env, db + i, insn & 31);
            }
        } else {
            for (int i = 0; i < n; i++) {
                set_reg(env, db + i, get_reg(env, sb + i));
            }
        }
        break;
    }
    case 0x640: /* spanbit */
        t1 = get_src1(env, insn);
        res = 0xffffffff;
        set_cc(env, 0);
        for (int i = 31; i >= 0; i--) {
            if (!(t1 & (1u << i))) {
                set_cc(env, 2);
                res = i;
                break;
            }
        }
        set_reg(env, dst, res);
        break;
    case 0x641: /* scanbit */
        t1 = get_src1(env, insn);
        res = 0xffffffff;
        set_cc(env, 0);
        for (int i = 31; i >= 0; i--) {
            if (t1 & (1u << i)) {
                set_cc(env, 2);
                res = i;
                break;
            }
        }
        set_reg(env, dst, res);
        break;
    case 0x644: /* dmovt */
        t1 = get_src1(env, insn);
        set_reg(env, dst, t1);
        set_cc(env, ((t1 & 0xff) < 0x30 || (t1 & 0xff) > 0x39) ? 2 : 0);
        break;
    case 0x645: /* modac */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, env->ac);
        env->ac = (env->ac & ~t1) | (t2 & t1);
        break;
    case 0x655: /* modpc */
        t1 = get_src2(env, insn);
        t2 = get_reg(env, dst);
        res = env->pc;
        env->pc = (env->pc & ~t1) | (t2 & t1);
        set_reg(env, dst, res);
        break;
    case 0x660: /* calls */
        t1 = get_src1(env, insn);
        if (env->sat) {
            uint32_t spt = read_mem(env, env->sat + 152, 4, ra);
            uint32_t entry;

            if (spt) {
                entry = read_mem(env, spt + 48 + 4 * t1, 4, ra);
                if ((entry & 3) == 0) {
                    return do_call(env, entry, env->ip + 4);
                }
            }
        }
        qemu_log_mask(LOG_UNIMP, "i960: calls without valid system "
                      "procedure table at 0x%08x\n", env->ip);
        break;
    case 0x66d: /* flushreg */
        break;
    case 0x701: /* mulo */
    case 0x741: /* muli */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        set_reg(env, dst, t2 * t1);
        break;
    case 0x708: /* remo */
    case 0x748: /* remi */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        if (t1 != 0) {
            set_reg(env, dst, code == 0x748 ?
                    (uint32_t)((int32_t)t2 % (int32_t)t1) : t2 % t1);
        }
        break;
    case 0x70b: /* divo */
    case 0x74b: /* divi */
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        if (t1 != 0) {
            set_reg(env, dst, code == 0x74b ?
                    (uint32_t)((int32_t)t2 / (int32_t)t1) : t2 / t1);
        }
        break;
    case 0x749: /* modi */ {
        int32_t s1, s2, d;
        t1 = get_src1(env, insn);
        t2 = get_src2(env, insn);
        s1 = (int32_t)t1;
        s2 = (int32_t)t2;
        if (s1 != 0) {
            d = s2 - (s2 / s1) * s1;
            if (((s1 ^ s2) < 0) && d != 0) {
                d += s1;
            }
            set_reg(env, dst, (uint32_t)d);
        }
        break;
    }
    default:
        qemu_log_mask(LOG_UNIMP, "i960: unimplemented special opcode "
                      "0x%03x at 0x%08x (insn 0x%08x)\n",
                      code, env->ip, insn);
        break;
    }
    return env->ip + 4;
}

void HELPER(exec_insn)(CPUI960State *env, uint32_t insn)
{
    uintptr_t ra = GETPC();
    unsigned op = (insn >> 24) & 0xff;
    uint32_t next = env->ip + 4;

    switch (op) {
    case 0x08 ... 0x0b:
    case 0x10 ... 0x1f:
        next = exec_ctrl(env, insn);
        break;
    case 0x20 ... 0x3f:
        exec_compare_branch(env, insn);
        return;
    case 0x58:
    case 0x59:
    case 0x5a:
    case 0x5b:
    case 0x5c:
        exec_register(env, insn);
        break;
    case 0x5d:
    case 0x5e:
    case 0x5f:
    case 0x64:
    case 0x65:
    case 0x66:
    case 0x70:
    case 0x74:
        next = exec_special(env, insn, ra);
        break;
    case 0x80 ... 0xc2:
        next = exec_memory(env, insn, ra);
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "i960: unimplemented opcode 0x%02x at "
                      "0x%08x (insn 0x%08x)\n", op, env->ip, insn);
        break;
    }

    if (op >= 0x20 && op <= 0x3f) {
        return;
    }
    env->ip = next;
}
