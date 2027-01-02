/* SPDX-License-Identifier: GPL-2.0-or-later */
	.globl _start
_start:				/* OpenBIOS starts us here, r5 = client interface */
	mfmsr	3
	rlwinm	3,3,0,17,15	/* interrupts off */
	mtmsr	3
	isync
	lis	1,stack_top@ha
	addi	1,1,stack_top@l
	li	0,0
	stwu	0,-16(1)
	lis	4,1f@ha
	addi	4,4,1f@l
	mtsrr0	4
	li	3,0x3000	/* FP + ME, no address translation */
	mtsrr1	3
	sync
	rfi
1:	bl	main
2:	b	2b

/* void go(entry, r3..r8 args[]) : translation on, jump to the kernel */
	.globl	go
go:	mr	12,3
	mr	11,4
	lwz	3,0(11)
	lwz	4,4(11)
	lwz	5,8(11)
	lwz	6,12(11)
	lwz	7,16(11)
	lwz	8,20(11)
	mtsrr0	12
	li	0,0x3030	/* FP + ME + IR + DR */
	mtsrr1	0
	sync
	isync
	rfi

	.globl	flush
flush:	/* flush(start, end): data to memory, instruction cache out */
	rlwinm	3,3,0,0,26
1:	dcbst	0,3
	sync
	icbi	0,3
	addi	3,3,32
	cmplw	3,4
	blt	1b
	sync
	isync
	blr

	.globl	tlbflush
tlbflush:
	li	3,0x400
	mtctr	3
	li	3,0
1:	tlbie	3
	addi	3,3,0x1000
	bdnz	1b
	sync
	isync
	blr
	.section .rodata
	.globl image, image_end
	.balign 16
image:	.incbin "minixppc"
image_end:
	.bss
	.balign 16
	.space 32768
stack_top:
