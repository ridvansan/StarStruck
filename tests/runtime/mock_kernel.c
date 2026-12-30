/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_kernel - interrupts and memory protection, for code that runs without the kernel

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>

#include "interrupt/irq.h"
#include "memory/memory.h"
#include "runtime/mock_kernel.h"
#include "runtime/test.h"
#include "scheduler/threads.h"

static bool InterruptsAreDisabled;
static u32 ProtectedStart, ProtectedEnd, ReadOnlyStart, ReadOnlyEnd;

void MockSetProtectedMemory(const void* protectedStart, u32 protectedSize, const void* readOnlyStart, u32 readOnlySize)
{
	ProtectedStart = (u32)protectedStart;
	ProtectedEnd = ProtectedStart + protectedSize;
	ReadOnlyStart = (u32)readOnlyStart;
	ReadOnlyEnd = ReadOnlyStart + readOnlySize;
}

void MockCheckInterruptsAreEnabled(void)
{
	CHECK(!InterruptsAreDisabled);
}

u32 DisableInterrupts(void)
{
	const bool wereDisabled = InterruptsAreDisabled;
	InterruptsAreDisabled = true;
	return wereDisabled;
}

void RestoreInterrupts(u32 cookie)
{
	InterruptsAreDisabled = cookie != 0;
}

static bool Overlaps(u32 start, u32 size, u32 otherStart, u32 otherEnd)
{
	return start < otherEnd && otherStart < start + size;
}

// type is 3 to read and 4 to write
s32 CheckMemoryPointer(const void* ptr, u32 size, u32 type, u32 pid, u32 domainPid)
{
	(void)domainPid;
	CHECK_EQUAL(pid, CurrentThread->ProcessId);
	if (ptr == NULL || Overlaps((u32)ptr, size, ProtectedStart, ProtectedEnd))
		return IPC_EINVAL;

	return type == 4 && Overlaps((u32)ptr, size, ReadOnlyStart, ReadOnlyEnd) ? IPC_EINVAL : IPC_SUCCESS;
}
