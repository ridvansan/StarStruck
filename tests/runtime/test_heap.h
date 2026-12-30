/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	test_heap - a heap that finds leaks and writes behind a block

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#define TEST_HEAP_MAX_BLOCKS 0x200

typedef struct
{
	u8* Data;
	u32 Size;
} TestHeapBlock;

typedef struct
{
	u8* Memory;
	u32 Size;
	u32 BlockCount;
	TestHeapBlock Blocks[TEST_HEAP_MAX_BLOCKS]; // sorted by address
} TestHeap;

void TestHeapReset(TestHeap* heap, void* memory, u32 size);
// NULL when the heap is full. The block is filled with something that is not zero
void* TestHeapAllocate(TestHeap* heap, u32 size, u32 alignment);
// false when this is not a block of the heap
bool TestHeapFree(TestHeap* heap, void* data);
