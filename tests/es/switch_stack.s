/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	switch_stack - runs code on another stack

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <asminc.h>

.arm

/* void SwitchStack(u32* savedStack, u32 newStack)
 * Goes on where the owner of the new stack called this, or at the start of a new stack: 8 registers and an address */
BEGIN_ASM_FUNC SwitchStack
	push	{r4-r11, lr}
	str		sp, [r0]
	mov		sp, r1
	pop		{r4-r11, lr}
	bx		lr
END_ASM_FUNC

/* s32 CallOnStack(const void* function, const u32 arguments[8], u32 stackTop) */
BEGIN_ASM_FUNC CallOnStack
	push	{r4-r6, lr}
	mov		r4, sp
	mov		r12, r0
	mov		r5, r1
	sub		sp, r2, #0x10
	add		lr, r5, #0x10
	ldm		lr, {r0-r3}
	stm		sp, {r0-r3}
	ldm		r5, {r0-r3}
	blx		r12
	mov		sp, r4
	pop		{r4-r6, pc}
END_ASM_FUNC
