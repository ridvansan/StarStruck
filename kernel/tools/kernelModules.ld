/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	Copyright (C) 2023	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

PHDRS
{
	crypto		PT_LOAD FLAGS(0x00000007) /* Read | Write | Execute */;
}

MEMORY 
{
	crypto		: ORIGIN = 0x13A70000, LENGTH = 128K
}

__crypto_addr = ORIGIN(crypto);
__crypto_size = LENGTH(crypto);

SECTIONS
{
	/* every file pattern needs its own section list: "aes* sha*(.bss)" would place all sections of aes*, debug info included */
	.crypto.bss (NOLOAD):
	{
		aes*(.dynbss .gnu.linkonce.b* .bss* COMMON)
		sha*(.dynbss .gnu.linkonce.b* .bss* COMMON)
		hmac*(.dynbss .gnu.linkonce.b* .bss* COMMON)
		iosc*(.dynbss .gnu.linkonce.b* .bss* COMMON)
		keyring*(.dynbss .gnu.linkonce.b* .bss* COMMON)
		bigint*(.dynbss .gnu.linkonce.b* .bss* COMMON)
		curvePoint*(.dynbss .gnu.linkonce.b* .bss* COMMON)
		uint233*(.dynbss .gnu.linkonce.b* .bss* COMMON)
		wideUint233*(.dynbss .gnu.linkonce.b* .bss* COMMON)
		. = ALIGN(4);
	} > crypto :crypto

	.crypto : ALIGN(0x40)
	{
		*(.crypto.text*)
		aes*(.text .text.* .gnu.linkonce.t*)
		sha*(.text .text.* .gnu.linkonce.t*)
		hmac*(.text .text.* .gnu.linkonce.t*)
		iosc*(.text .text.* .gnu.linkonce.t*)
		keyring*(.text .text.* .gnu.linkonce.t*)
		bigint*(.text .text.* .gnu.linkonce.t*)
		curvePoint*(.text .text.* .gnu.linkonce.t*)
		uint233*(.text .text.* .gnu.linkonce.t*)
		wideUint233*(.text .text.* .gnu.linkonce.t*)
		. = ALIGN(4);
		*(.crypto.data*)
		aes*(.rodata .roda .rodata.* .data .data.* .gnu.linkonce.d*)
		sha*(.rodata .roda .rodata.* .data .data.* .gnu.linkonce.d*)
		hmac*(.rodata .roda .rodata.* .data .data.* .gnu.linkonce.d*)
		iosc*(.rodata .roda .rodata.* .data .data.* .gnu.linkonce.d*)
		keyring*(.rodata .roda .rodata.* .data .data.* .gnu.linkonce.d*)
		bigint*(.rodata .roda .rodata.* .data .data.* .gnu.linkonce.d*)
		curvePoint*(.rodata .roda .rodata.* .data .data.* .gnu.linkonce.d*)
		uint233*(.rodata .roda .rodata.* .data .data.* .gnu.linkonce.d*)
		wideUint233*(.rodata .roda .rodata.* .data .data.* .gnu.linkonce.d*)
		. = ALIGN(4);
	} > crypto :crypto
}