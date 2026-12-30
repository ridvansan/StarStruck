/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_kernel - interrupts and memory protection, for code that runs without the kernel

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

// memory the process can not use at all (0, 0 for none), and memory it can only read
void MockSetProtectedMemory(const void* protectedStart, u32 protectedSize, const void* readOnlyStart, u32 readOnlySize);
void MockCheckInterruptsAreEnabled(void);
