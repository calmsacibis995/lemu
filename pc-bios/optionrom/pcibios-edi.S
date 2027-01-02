/*
 * Keep EDI over the PCI BIOS installation check, for QNX 6
 *
 * INT 1Ah, AX=B101h ("is there a PCI BIOS?") returns the address of the
 * 32-bit entry point in EDI.  The boot code of QNX 6.0 to 6.4 does not
 * expect that: EDI holds the address where it puts the answer, and the
 * answer gets lost.  QNX 6.1 and later then start no PCI server, so that
 * they have no network card and no DMA on the disk.  QNX 6.5 saves EDI
 * itself.
 *
 * Use it with -option-rom pcibios-edi.bin.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "optionrom.h"

OPTION_ROM_START

	pushw	%ax
	pushw	%ds
	xorw	%ax, %ax
	movw	%ax, %ds
	movl	(0x1a * 4), %eax
	movl	%eax, %cs:old_int1a
	movw	$int1a, (0x1a * 4)
	movw	%cs, (0x1a * 4 + 2)
	popw	%ds
	popw	%ax
	lret

int1a:
	cmpw	$0xb101, %ax
	je	1f
	ljmpw	*%cs:old_int1a
1:
	pushl	%edi
	pushfw
	lcallw	*%cs:old_int1a
	popl	%edi
	/* give the caller the carry flag of the BIOS */
	pushw	%bp
	movw	%sp, %bp
	jc	2f
	andw	$~1, 6(%bp)
	jmp	3f
2:
	orw	$1, 6(%bp)
3:
	popw	%bp
	iretw

	.align 4
old_int1a:
	.long	0

OPTION_ROM_END
