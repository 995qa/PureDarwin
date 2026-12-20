/* Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause */
OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

PHDRS
{
	stub PT_LOAD FLAGS(5);
	text PT_LOAD FLAGS(5);
	ro PT_LOAD FLAGS(4);
	data PT_LOAD FLAGS(6);
}

SECTIONS
{
	. = 0;
	.text.ps4stub : ALIGN(0x1000)
	{
		ps4_stub_page = .;
		KEEP(*(.text.ps4stub))
	} :stub

	. = ALIGN(0x1000);
	.text :
	{
		KEEP(*(.text.entry))
		*(.text .text.*)
	} :text

	.rodata : ALIGN(0x1000)
	{
		*(.rodata .rodata.*)
	} :ro

	. = ALIGN(0x1000);
	.data :
	{
		*(.data .data.*)
	} :data

	.bss : ALIGN(16)
	{
		__bss_start = .;
		*(.bss .bss.*)
		*(COMMON)
		__bss_end = .;
	} :data

	.rela.dyn : ALIGN(8)
	{
		*(.rela.dyn)
		*(.rela.*)
	}

	/DISCARD/ :
	{
		*(.eh_frame)
		*(.eh_frame_hdr)
		*(.comment)
		*(.note .note.*)
		*(.gnu.hash)
		*(.hash)
		*(.dynsym)
		*(.dynstr)
		*(.dynamic)
		*(.got)
		*(.got.plt)
	}
}
