/* SPDX-License-Identifier: GPL-2.0-or-later */
SECTIONS { . = 0x01000000; .all : { start.o(.text) *(.text*) *(.rodata*) *(.sdata*) *(.data*) *(.sbss*) *(.bss*) *(COMMON) LONG(0) } /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) } }
