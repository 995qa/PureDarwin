/* Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause */
	.section .text.entry,"ax",@progbits
	.global _start
	.hidden _start
	.type _start,@function
_start:
	mov	(%rsp), %rdi
	xor	%rbp, %rbp
	jmp	ps4_main
1:	cli
	hlt
	jmp	1b
	.size _start, . - _start
