/*
 * Intel i960 CPU QOM header.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef I960_CPU_QOM_H
#define I960_CPU_QOM_H

#include "hw/core/cpu.h"

#define TYPE_I960_CPU "i960-cpu"
#define TYPE_I960_KB_CPU "i960-kb-cpu"

OBJECT_DECLARE_CPU_TYPE(I960CPU, I960CPUClass, I960_CPU)

#define I960_CPU_TYPE_SUFFIX "-" TYPE_I960_CPU
#define I960_CPU_TYPE_NAME(name) (name I960_CPU_TYPE_SUFFIX)

#endif
