/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	test runtime - memory layout of a test program, armsim has 16MB of memory at 0

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

OUTPUT_FORMAT("elf32-bigarm")
OUTPUT_ARCH(arm)
ENTRY(_start)

SECTIONS
{
	. = 0x10000;
	.text : { KEEP(*(.start)) *(.text .text.* .syscalls) *(.glue_7 .glue_7t) }
	.rodata : { *(.rodata .rodata.*) }
	.data : ALIGN(0x40) { *(.data .data.*) }
	.bss : ALIGN(0x40) { *(.bss .bss.* COMMON) }
	ASSERT(. < 0xF00000, "the test program is too big")
	/DISCARD/ : { *(.ARM.exidx* .ARM.extab*) }
}
