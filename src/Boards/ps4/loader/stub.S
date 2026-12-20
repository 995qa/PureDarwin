/* Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause */
	.section .text.ps4stub,"ax",@progbits
	.global ps4_stub_page
	.hidden ps4_stub_page
	.global ps4_stub_entry
	.hidden ps4_stub_entry
	.type ps4_stub_entry,@function
ps4_stub_page:
ps4_stub_entry:
	cli
	cld
	mov	%rbx, %cr3
	lea	ps4_stub_entry(%rip), %rdx
	lea	ps4_stub_low(%rip), %rax
	sub	%rdx, %rax
	add	$0x4000, %rax
	jmp	*%rax

	.p2align 4
ps4_stub_low:
	mov	$0x6000, %esp
	mov	0x6000, %rsi
	mov	$0x100000, %edi
	mov	0x6008, %rcx
	rep	movsb
	mov	0x6010, %rsi
	mov	$0x4000000, %edi
	mov	0x6018, %rcx
	rep	movsb
	lgdt	0x67f0
	pushq	$0x08
	lea	ps4_stub_prot32(%rip), %rax
	push	%rax
	.byte	0x48, 0xcb

	.code32
ps4_stub_prot32:
	mov	$0x10, %ax
	mov	%ax, %ds
	mov	%ax, %es
	mov	%ax, %ss
	mov	%ax, %fs
	mov	%ax, %gs
	mov	%cr0, %eax
	and	$0x7fffffff, %eax
	mov	%eax, %cr0
	mov	$0xc0000080, %ecx
	rdmsr
	and	$0xfffffeff, %eax
	wrmsr
	xor	%eax, %eax
	mov	%eax, %cr4
	mov	$0x7800, %esp
	mov	$0x4000000, %eax
	mov	0x6020, %ebx
	jmp	*%ebx

	.text
	.code64
	.global ps4_jump_to_stub
	.hidden ps4_jump_to_stub
	.type ps4_jump_to_stub,@function
ps4_jump_to_stub:
	mov	%rdi, %rbx
	mov	%rsi, %rax
	cld
	jmp	*%rax
	.size ps4_jump_to_stub, . - ps4_jump_to_stub
