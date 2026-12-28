/*
 * Intel i960 CPU model.
 *
 * The initial model is an 80960KB (Kx) integer core with no MMU and no
 * floating point unit.  Local register frames are kept in a small host
 * side frame cache instead of being spilled to guest memory.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/qemu-print.h"
#include "qapi/error.h"
#include "cpu.h"
#include "exec/translation-block.h"
#include "accel/tcg/cpu-ops.h"
#include "exec/cputlb.h"
#include "exec/page-protection.h"
#include "exec/target_page.h"
#include "tcg/debug-assert.h"

static void i960_cpu_set_pc(CPUState *cs, vaddr value)
{
    CPUI960State *env = cpu_env(cs);
    env->ip = value;
}

static vaddr i960_cpu_get_pc(CPUState *cs)
{
    CPUI960State *env = cpu_env(cs);
    return env->ip;
}

static TCGTBCPUState i960_get_tb_cpu_state(CPUState *cs)
{
    CPUI960State *env = cpu_env(cs);

    return (TCGTBCPUState){ .pc = env->ip, .flags = 0 };
}

static void i960_cpu_synchronize_from_tb(CPUState *cs,
                                         const TranslationBlock *tb)
{
    CPUI960State *env = cpu_env(cs);
    tcg_debug_assert(!tcg_cflags_has(cs, CF_PCREL));
    env->ip = tb->pc;
}

static void i960_restore_state_to_opc(CPUState *cs,
                                      const TranslationBlock *tb,
                                      const uint64_t *data)
{
    CPUI960State *env = cpu_env(cs);
    env->ip = data[0];
}

static bool i960_cpu_has_work(CPUState *cs)
{
    return false;
}

static bool i960_cpu_exec_interrupt(CPUState *cs, int interrupt_request)
{
    return false;
}

static int i960_cpu_mmu_index(CPUState *cs, bool ifetch)
{
    return 0;
}

bool i960_cpu_tlb_fill(CPUState *cs, vaddr addr, int size,
                       MMUAccessType access_type, int mmu_idx,
                       bool probe, uintptr_t retaddr)
{
    vaddr page = addr & TARGET_PAGE_MASK;

    /* The 80960KB has a flat 32-bit physical address space. */
    tlb_set_page(cs, page, page, PAGE_READ | PAGE_WRITE | PAGE_EXEC,
                 mmu_idx, TARGET_PAGE_SIZE);
    return true;
}

static void i960_cpu_set_int(void *opaque, int irq, int level)
{
    I960CPU *cpu = opaque;
    CPUI960State *env = &cpu->env;

    if (irq >= 0 && irq < 4) {
        env->irq_level[irq] = level != 0;
    }
}

static void i960_cpu_init(Object *obj)
{
    qdev_init_gpio_in(DEVICE(obj), i960_cpu_set_int, 4);
}

static void i960_cpu_reset_hold(Object *obj, ResetType type)
{
    CPUState *cs = CPU(obj);
    I960CPUClass *icc = I960_CPU_GET_CLASS(obj);
    CPUI960State *env = cpu_env(cs);

    if (icc->parent_phases.hold) {
        icc->parent_phases.hold(obj, type);
    }

    memset(env, 0, offsetof(CPUI960State, end_reset_fields));
    env->ip = 0;
}

static ObjectClass *i960_cpu_class_by_name(const char *cpu_model)
{
    return object_class_by_name(cpu_model);
}

static void i960_cpu_realize(DeviceState *dev, Error **errp)
{
    CPUState *cs = CPU(dev);
    I960CPUClass *icc = I960_CPU_GET_CLASS(dev);
    Error *local_err = NULL;

    cpu_common_realize(cs, &local_err);
    if (local_err) {
        error_propagate(errp, local_err);
        return;
    }

    qemu_init_vcpu(cs);
    cpu_reset(cs);
    icc->parent_realize(dev, errp);
}

void i960_cpu_dump_state(CPUState *cs, FILE *f, int flags)
{
    CPUI960State *env = cpu_env(cs);
    int i;

    qemu_fprintf(f, "IP=%08x AC=%08x PC=%08x SAT=%08x PRCB=%08x\n",
                 env->ip, env->ac, env->pc, env->sat, env->prcb);
    for (i = 0; i < 16; i++) {
        qemu_fprintf(f, "%sr%02d=%08x", (i & 3) ? " " : "\n", i,
                     env->r[i]);
    }
    qemu_fprintf(f, "\n");
    for (i = 0; i < 16; i++) {
        qemu_fprintf(f, "%sg%02d=%08x", (i & 3) ? " " : "\n", i,
                     env->g[i]);
    }
    qemu_fprintf(f, "\n");
}

#include "hw/core/sysemu-cpu-ops.h"

static const struct SysemuCPUOps i960_sysemu_ops = {
    .has_work = i960_cpu_has_work,
};

static const TCGCPUOps i960_tcg_ops = {
    .guest_default_memory_order = 0,
    .mttcg_supported = false,
    .initialize = i960_translate_init,
    .translate_code = i960_translate_code,
    .get_tb_cpu_state = i960_get_tb_cpu_state,
    .synchronize_from_tb = i960_cpu_synchronize_from_tb,
    .restore_state_to_opc = i960_restore_state_to_opc,
    .mmu_index = i960_cpu_mmu_index,
    .tlb_fill = i960_cpu_tlb_fill,
    .pointer_wrap = cpu_pointer_wrap_uint32,
    .cpu_exec_reset = cpu_reset,
    .cpu_exec_interrupt = i960_cpu_exec_interrupt,
};

static void i960_cpu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    CPUClass *cc = CPU_CLASS(klass);
    I960CPUClass *icc = I960_CPU_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    device_class_set_parent_realize(dc, i960_cpu_realize,
                                    &icc->parent_realize);
    resettable_class_set_parent_phases(rc, NULL, i960_cpu_reset_hold, NULL,
                                       &icc->parent_phases);

    cc->class_by_name = i960_cpu_class_by_name;
    cc->dump_state = i960_cpu_dump_state;
    cc->set_pc = i960_cpu_set_pc;
    cc->get_pc = i960_cpu_get_pc;
    cc->sysemu_ops = &i960_sysemu_ops;
    cc->gdb_read_register = i960_cpu_gdb_read_register;
    cc->gdb_write_register = i960_cpu_gdb_write_register;
    cc->tcg_ops = &i960_tcg_ops;
}

static const TypeInfo i960_cpu_info = {
    .name = TYPE_I960_CPU,
    .parent = TYPE_CPU,
    .instance_size = sizeof(I960CPU),
    .instance_align = __alignof__(I960CPU),
    .instance_init = i960_cpu_init,
    .abstract = true,
    .class_size = sizeof(I960CPUClass),
    .class_init = i960_cpu_class_init,
};

static const TypeInfo i960_kb_cpu_info = {
    .name = TYPE_I960_KB_CPU,
    .parent = TYPE_I960_CPU,
};

static void i960_cpu_register_types(void)
{
    type_register_static(&i960_cpu_info);
    type_register_static(&i960_kb_cpu_info);
}

type_init(i960_cpu_register_types)
