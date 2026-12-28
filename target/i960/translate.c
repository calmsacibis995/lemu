/*
 * i960 translation: execute one guest instruction through the interpreter
 * helper.  All architectural state and instruction semantics live in
 * helper.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/translator.h"
#include "exec/helper-proto.h"
#include "exec/helper-gen.h"
#include "exec/log.h"
#include "tcg/tcg-op.h"

#define HELPER_H "helper.h"
#include "exec/helper-info.c.inc"
#undef HELPER_H

typedef struct DisasContext {
    DisasContextBase base;
} DisasContext;

static void i960_tr_init_disas_context(DisasContextBase *dcbase,
                                       CPUState *cs)
{
    DisasContext *ctx = container_of(dcbase, DisasContext, base);
    ctx->base.max_insns = 1;
}

static void i960_tr_tb_start(DisasContextBase *db, CPUState *cs)
{
}

static void i960_tr_insn_start(DisasContextBase *dcbase, CPUState *cs)
{
    DisasContext *ctx = container_of(dcbase, DisasContext, base);
    tcg_gen_insn_start(ctx->base.pc_first, 0, 0);
}

static void i960_tr_translate_insn(DisasContextBase *dcbase, CPUState *cs)
{
    DisasContext *ctx = container_of(dcbase, DisasContext, base);
    vaddr pc = ctx->base.pc_first;
    uint32_t insn;

    insn = translator_ldl_end(cpu_env(cs), &ctx->base, pc, MO_LEUL);
    gen_helper_exec_insn(tcg_env, tcg_constant_i32(insn));
    ctx->base.pc_next = pc + 4;
    ctx->base.is_jmp = DISAS_TOO_MANY;
}

static void i960_tr_tb_stop(DisasContextBase *dcbase, CPUState *cs)
{
    tcg_gen_exit_tb(NULL, 0);
}

static const TranslatorOps i960_tr_ops = {
    .init_disas_context = i960_tr_init_disas_context,
    .tb_start           = i960_tr_tb_start,
    .insn_start         = i960_tr_insn_start,
    .translate_insn     = i960_tr_translate_insn,
    .tb_stop            = i960_tr_tb_stop,
};

void i960_translate_code(CPUState *cs, TranslationBlock *tb,
                         int *max_insns, vaddr pc, void *host_pc)
{
    DisasContext dc = { };
    translator_loop(cs, tb, max_insns, pc, host_pc, &i960_tr_ops, &dc.base,
                    TCG_TYPE_VA);
}

void i960_translate_init(void)
{
}
