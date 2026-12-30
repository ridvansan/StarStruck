/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	es_syscalls_test - the syscalls that only ES can use: hardware access, access rights and priorities

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <string.h>

#include "core/hollywood.h"
#include "memory/ahb.h"
#include "messaging/messageQueue.h"
#include "messaging/resourceManager.h"
#include "filedesc/filedesc_types.h"
#include "runtime/mock_kernel.h"
#include "runtime/test.h"
#include "scheduler/threads.h"

MessageQueue MessageQueues[MAX_MESSAGEQUEUES];
FileDescriptor AesFileDescriptor, ShaFileDescriptor;

static u32 Bits[IPC_RIGHTS_SIZE * 8];

static void SetProcess(u32 processId)
{
	CurrentThread->ProcessId = processId;
	MessageQueues[0].ProcessId = processId;
}

static void TestAhbProtection(void)
{
	write32(HW_MEMMIRR, 0x20);
	write32(HW_AHBPROT, 0x40000000);
	write16(MEM_PROT_REG, 0xFFFF);
	write16(MEM_COMPAT, 0xFFFF);

	SetProcess(DIId);
	CHECK_EQUAL(SetAhbProtection(true), IPC_EACCES);
	CHECK_EQUAL(SetAhbProtection(false), IPC_EACCES);
	CHECK_EQUAL(read32(HW_AHBPROT), 0x40000000);

	SetProcess(ESId);
	CHECK_EQUAL(SetAhbProtection(true), IPC_SUCCESS);
	CHECK_EQUAL(read32(HW_MEMMIRR), 0x28);
	CHECK_EQUAL(read32(HW_AHBPROT), 0xC0000DFE);
	CHECK_EQUAL(read16(MEM_PROT_REG), 0);
	CHECK_EQUAL(read16(MEM_COMPAT), 0xFFFF);

	write16(MEM_PROT_REG, 0xFFFF);
	write32(HW_AHBPROT, 0xFFFFFFFF);
	CHECK_EQUAL(SetAhbProtection(false), IPC_SUCCESS);
	CHECK_EQUAL(read32(HW_MEMMIRR), 0x20);
	CHECK_EQUAL(read32(HW_AHBPROT), 0x7FFFF201);
	CHECK_EQUAL(read16(MEM_PROT_REG), 0xFFFF);
	CHECK_EQUAL(read16(MEM_COMPAT), 0x18);
	MockCheckInterruptsAreEnabled();
}

static u32 HashDevice(const char* path, u32 salt)
{
	u32 hash = (~salt & 0xFFFF) << 16 | salt;
	for (; *path != '\0'; path++) hash ^= hash * 128 + (u8)*path + hash / 32;

	return hash;
}

static void PutBits(u32 position, u32 count, u32 value)
{
	for (u32 bit = 0; bit < count; bit++) Bits[position + bit] = value >> bit & 1;
}

// Finds a table that lets the ppc open one device and not the other, like the tool that makes discs has to
static void MakeRights(const char* allowed, const char* denied, u32 count, u8 rights[IPC_RIGHTS_SIZE])
{
	for (u32 salt = 0; salt < 0x1000; salt++)
	{
		const u32 allowedHash = HashDevice(allowed, salt);
		const u32 deniedHash = HashDevice(denied, salt);
		// the last entry of the table is used for the allowed device
		if (allowedHash % count != count - 1 || (allowedHash & ~deniedHash) == 0)
			continue;

		PutBits(0, 12, salt);
		PutBits(12, 4, count);
		for (u32 bit = 31; bit < 32; bit--)
			if ((allowedHash & ~deniedHash) >> bit & 1)
			{
				for (u32 index = 0; index < count; index++) PutBits(16 + index * 5, 5, bit);
				break;
			}
		break;
	}

	memset(rights, 0, IPC_RIGHTS_SIZE);
	for (u32 position = 0; position < ARRAY_LENGTH(Bits); position++)
		rights[position / 8] |= (u8)(Bits[position] << (position % 8));
}

static void TestIpcAccessRights(void)
{
	const u8 noRights[IPC_RIGHTS_SIZE] = { 0 };
	u8 rights[IPC_RIGHTS_SIZE];

	SetProcess(DIId);
	CHECK_EQUAL(RegisterResourceManager("/dev/di", 0), IPC_SUCCESS);
	CHECK_EQUAL(RegisterResourceManager("/dev/usb/oh0", 0), IPC_SUCCESS);
	MakeRights("/dev/di", "/dev/usb/oh0", 15, rights);
	CHECK_EQUAL(SetIpcAccessRights(rights), IPC_EACCES);
	CHECK_EQUAL(ResourceManagers[1].PpcHasAccessRights, 1);

	SetProcess(ESId);
	MockSetProtectedMemory(rights + IPC_RIGHTS_SIZE - 1, 1, NULL, 0);
	CHECK_EQUAL(SetIpcAccessRights(rights), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, NULL, 0);

	// no table: the ppc can open everything, and it can still be set after this
	CHECK_EQUAL(SetIpcAccessRights(noRights), IPC_SUCCESS);
	CHECK_EQUAL(ResourceManagers[0].PpcHasAccessRights, 1);
	CHECK_EQUAL(ResourceManagers[1].PpcHasAccessRights, 1);

	write32(HW_IPC_ARMCTRL, 0);
	CHECK_EQUAL(SetIpcAccessRights(rights), IPC_SUCCESS);
	CHECK_EQUAL(ResourceManagers[0].PpcHasAccessRights, 1);
	CHECK_EQUAL(ResourceManagers[1].PpcHasAccessRights, 0);
	CHECK_EQUAL(read32(HW_IPC_ARMCTRL), 0x38);

	// the table can only be set once
	CHECK_EQUAL(SetIpcAccessRights(noRights), IPC_EINVAL);
	CHECK_EQUAL(ResourceManagers[1].PpcHasAccessRights, 0);

	// and it is also used for a device that comes later
	memset(&ResourceManagers[1], 0, sizeof(ResourceManagers[1]));
	CHECK_EQUAL(RegisterResourceManager("/dev/usb/oh0", 0), IPC_SUCCESS);
	CHECK_EQUAL(ResourceManagers[1].PpcHasAccessRights, 0);
	MockCheckInterruptsAreEnabled();
}

static s32 CreateThreadFor(u32 creator, u32 argument, s32 priority)
{
	SetProcess(creator);
	const s32 threadId = CreateThread(0x1000, (void*)argument, (u32*)0x2000, 0x100, priority, 1);
	SetProcess(ESId);
	return threadId;
}

static s32 SetPriority(u32 processId, s32 priority)
{
	const ProcessPriority entry = { .ProcessId = processId, .Priority = priority };
	return SetProcessPriorities(&entry, 1);
}

static s32 GetPriority(u32 processId)
{
	ProcessPriority entry = { .ProcessId = processId, .Priority = -1 };
	CHECK_EQUAL(GetProcessPriorities(&entry, 1), IPC_SUCCESS);
	CHECK_EQUAL(entry.ProcessId, processId);
	return entry.Priority;
}

static void TestProcessPriorities(void)
{
	// the argument only counts for the kernel and ES
	const s32 fsThread = CreateThreadFor(FSId, EHCIId, 0x58);
	CHECK(fsThread >= 0);
	CHECK_EQUAL(GetPriority(FSId), 0x58);
	CHECK_EQUAL(GetPriority(EHCIId), 0);

	// the first thread of DI is made by ES, the others by DI itself
	const s32 mainThread = CreateThreadFor(ESId, DIId, 0x50);
	Threads[mainThread].ProcessId = DIId;
	const s32 worker = CreateThreadFor(DIId, NetId, 0x40);
	const s32 otherThread = CreateThreadFor(KernelId, SDIId, 0x30);
	Threads[otherThread].ProcessId = SDIId;
	const s32 esThread = CreateThreadFor(ESId, 0x1000, 0x20);
	CHECK(mainThread >= 0 && worker >= 0 && otherThread >= 0 && esThread >= 0);
	CHECK_EQUAL(GetPriority(DIId), 0x50);
	CHECK_EQUAL(GetPriority(NetId), 0);
	CHECK_EQUAL(GetPriority(SDIId), 0x30);
	CHECK_EQUAL(GetPriority(ESId), 0x20);

	Threads[worker].Priority = 0x38;
	CHECK_EQUAL(SetPriority(DIId, 0x60), IPC_SUCCESS);
	CHECK_EQUAL(GetPriority(DIId), 0x60);
	CHECK_EQUAL(Threads[mainThread].Priority, 0x60);
	CHECK_EQUAL(Threads[mainThread].InitialPriority, 0x60);
	CHECK_EQUAL(Threads[worker].Priority, 0x48);
	CHECK_EQUAL(Threads[worker].InitialPriority, 0x50);
	CHECK_EQUAL(Threads[otherThread].Priority, 0x30);
	CHECK_EQUAL(SetPriority(DIId, 0x50), IPC_SUCCESS);
	CHECK_EQUAL(Threads[worker].Priority, 0x38);

	// the entries before a bad one are used
	const ProcessPriority entries[] = { { SDIId, MAX_PROCESS_PRIORITY }, { FSId, 0x10 }, { DIId, 0x10 } };
	CHECK_EQUAL(SetProcessPriorities(entries, ARRAY_LENGTH(entries)), IPC_EACCES);
	CHECK_EQUAL(Threads[otherThread].Priority, MAX_PROCESS_PRIORITY);
	CHECK_EQUAL(GetPriority(DIId), 0x50);

	const u32 systemProcesses[] = { KernelId, ESId, FSId, KDId, STMId, PPCBOOTId };
	for (u32 index = 0; index < ARRAY_LENGTH(systemProcesses); index++)
		CHECK_EQUAL(SetPriority(systemProcesses[index], 0x10), IPC_EACCES);
	CHECK_EQUAL(SetPriority(MAX_PROCESSES, 0x10), IPC_EINVAL);
	CHECK_EQUAL(SetPriority(DIId, MAX_PROCESS_PRIORITY + 1), IPC_EINVAL);
	CHECK_EQUAL(SetPriority(DIId, -1), IPC_EINVAL);

	ProcessPriority entry = { .ProcessId = MAX_PROCESSES, .Priority = 0 };
	CHECK_EQUAL(GetProcessPriorities(&entry, 1), IPC_EINVAL);
	entry.ProcessId = DIId;
	CHECK_EQUAL(GetProcessPriorities(&entry, MAX_PROCESSES + 1), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, &entry, sizeof(entry));
	CHECK_EQUAL(GetProcessPriorities(&entry, 1), IPC_EINVAL);
	MockSetProtectedMemory(&entry, sizeof(entry), NULL, 0);
	CHECK_EQUAL(SetProcessPriorities(&entry, 1), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, NULL, 0);

	SetProcess(DIId);
	CHECK_EQUAL(GetProcessPriorities(&entry, 1), IPC_EACCES);
	CHECK_EQUAL(SetProcessPriorities(&entry, 1), IPC_EACCES);
	MockCheckInterruptsAreEnabled();
}

int main(void)
{
	CurrentThread = &Threads[0];
	CurrentThread->ThreadState = Running;
	CurrentThread->InitialPriority = MAX_PROCESS_PRIORITY;
	CurrentThread->Priority = MAX_PROCESS_PRIORITY;

	TestAhbProtection();
	TestIpcAccessRights();
	TestProcessPriorities();
	return TestFinish("es_syscalls");
}
