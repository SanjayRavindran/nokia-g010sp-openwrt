/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * VPE1 entry. Linked at 0x83f00000. No 0xC0DAFEED fixup: every address
 * is absolute (-G 0, no PIC). CP0 setup lives in sfp_vpe_main.
 * Copyright (c) 2026 the falcon-gpon-feed authors
 */
	.set noreorder
	.set noat
	.section .text.start, "ax"
	.globl _start
	.ent _start
_start:
	/*
	 * F3b/A4: own exception vectors before anything else. Status is 0
	 * (BEV=0, set by vpe_run), so exceptions go to EBase+0x180. Without
	 * this they would run Linux's handler on VPE1. EBase[29:12] only.
	 */
	.set	push
	.set	mips32r2
	la	$t0, _vectors
	mfc0	$t1, $15, 1
	ins	$t1, $t0, 12, 18
	mtc0	$t1, $15, 1
	ehb
	.set	pop
	la	$sp, _stack
	la	$a0, _bss_start
	la	$a1, _bss_end
1:
	beq	$a0, $a1, 2f
	nop
	sw	$zero, 0($a0)
	addiu	$a0, $a0, 4
	b	1b
	nop
2:
	la	$t9, sfp_vpe_main
	jalr	$t9
	nop
3:
	wait
	b	3b
	nop
	.end _start

	/*
	 * Vector area, 4 KiB aligned (vpe.ld puts it at load+0x1000).
	 * TLB refill +0, general +0x180, interrupt +0x200: release SDA and
	 * SCL (DIRCLR bits 7|8 of gpio1, same as release_both) and sleep.
	 * Never returns to Linux. Cache error (uncached alias) is not covered.
	 */
	.section .vectors, "ax"
	.balign 0x1000
	.globl _vectors
_vectors:
	b	park
	nop
	.balign 0x100
	b	park
	nop
	.balign 0x80
	b	park
	nop
	.balign 0x80
	b	park
	nop
park:
	lui	$t0, 0xbe80
	li	$t1, 0x180
	sw	$t1, 0x14c($t0)
	sync
4:	wait
	b	4b
	nop

	/* G5 loader fixup descriptor. This fixed-address image has no entries. */
	.section .rodata.fixups, "a"
	.balign 4
	.globl _fixup_table
_fixup_table:
	.word 0xC0DAFEED
	.word 2
	.word _fixup_table - 0x83f00000
