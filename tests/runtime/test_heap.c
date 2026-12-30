/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	test_heap - a heap that finds leaks and writes behind a block

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>

#include "runtime/test.h"
#include "runtime/test_heap.h"

#define GUARD_SIZE 0x20
#define GUARD_BYTE 0xA5
#define NEW_BYTE   0xCD

void TestHeapReset(TestHeap* heap, void* memory, u32 size)
{
	heap->Memory = memory;
	heap->Size = size;
	heap->BlockCount = 0;
}

void* TestHeapAllocate(TestHeap* heap, u32 size, u32 alignment)
{
	u32 address = ((u32)heap->Memory + alignment - 1) & ~(alignment - 1);
	u32 position = 0;

	// the first gap that is big enough
	for (; position < heap->BlockCount; position++)
	{
		const TestHeapBlock* block = &heap->Blocks[position];
		if (address + size + GUARD_SIZE <= (u32)block->Data)
			break;

		address = ((u32)block->Data + block->Size + GUARD_SIZE + alignment - 1) & ~(alignment - 1);
	}

	if (heap->BlockCount == TEST_HEAP_MAX_BLOCKS || address + size + GUARD_SIZE > (u32)heap->Memory + heap->Size)
		return NULL;

	for (u32 index = heap->BlockCount; index > position; index--)
		heap->Blocks[index] = heap->Blocks[index - 1];
	heap->Blocks[position] = (TestHeapBlock){ .Data = (u8*)address, .Size = size };
	heap->BlockCount++;
	memset((u8*)address, NEW_BYTE, size);
	memset((u8*)address + size, GUARD_BYTE, GUARD_SIZE);
	return (u8*)address;
}

bool TestHeapFree(TestHeap* heap, void* data)
{
	for (u32 position = 0; position < heap->BlockCount; position++)
	{
		const TestHeapBlock block = heap->Blocks[position];
		if (block.Data != data)
			continue;

		bool isGuardIntact = true;
		for (u32 index = 0; index < GUARD_SIZE; index++)
			isGuardIntact &= block.Data[block.Size + index] == GUARD_BYTE;
		CHECK(isGuardIntact);

		memset(block.Data, NEW_BYTE, block.Size);
		heap->BlockCount--;
		for (u32 index = position; index < heap->BlockCount; index++)
			heap->Blocks[index] = heap->Blocks[index + 1];
		return true;
	}

	return false;
}
