/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	test runtime - entry point of a test program

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

.syntax unified
.section .start, "ax", %progbits
.arm
.globl _start
_start:
	bl		main
	mov		r1, r0
	mov		r0, #0x18
	svc		0xAB
	b		.

.thumb
.section .text.SimulatorCall, "ax", %progbits
.globl SimulatorCall
.type SimulatorCall, %function
.thumb_func
SimulatorCall:
	svc		0xAB
	bx		lr
.size SimulatorCall, . - SimulatorCall
