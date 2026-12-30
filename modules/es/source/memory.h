/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - memory for the files and the crypto engines

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/syscalls.h>

// ES uses the heap of the kernel, that is always the first one
#define KERNEL_HEAPID    0

// The sha engine needs its input at a multiple of this. That is also enough for the aes engine and to not share a cache line
#define ENGINE_ALIGNMENT 0x40

static inline void* AllocateBuffer(u32 size)
{
	return OSAlignedAllocateMemory(KERNEL_HEAPID, size, ENGINE_ALIGNMENT);
}

static inline void FreeBuffer(void* buffer)
{
	if (buffer != NULL)
		OSFreeMemory(KERNEL_HEAPID, buffer);
}

static inline bool IsEngineAligned(const void* data)
{
	return ((u32)data & (ENGINE_ALIGNMENT - 1)) == 0;
}
