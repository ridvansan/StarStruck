/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	launch_module_test - starting a module from a file

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/module.h>
#include <ios/printk.h>
#include <string.h>

#include "core/iosElf.h"
#include "filedesc/calls.h"
#include "memory/ahb.h"
#include "memory/heaps.h"
#include "memory/memory.h"
#include "panic.h"
#include "runtime/mock_kernel.h"
#include "runtime/test.h"
#include "scheduler/threads.h"

#define FILE_ID      5
#define MODULE_PATH  "/title/00000001/0000003a/content/00000005.app"
#define CODE_SIZE    0x20
#define MEMORY_SIZE  0x40
#define MAX_BLOCKS   3
#define UNTOUCHED    0xEE
#define NO_FAILURE   ((u32) - 1)
#define THREAD_STACK 0x2000

typedef struct
{
	Elf32_Ehdr Header;
	Elf32_Phdr Segments[2];
	Elf32_Nhdr Note;
	ModuleInfo Module;
	u8 Code[CODE_SIZE];
} ModuleFile;

s32 KernelHeapId = 0;

static ModuleFile File;
static u32 Position;
static bool IsOpen;
static u32 ReadsLeft;
static u32 BlockCount;
static u32 MappedCount;
static u8 ModuleMemory[MEMORY_SIZE] ALIGNED(0x20);

// ---- the kernel

s32 OpenFD(const char* path, int mode)
{
	CHECK(!IsOpen && mode == Read && strncmp(path, MODULE_PATH, sizeof(MODULE_PATH)) == 0);
	IsOpen = true;
	Position = 0;
	return FILE_ID;
}

s32 CloseFD(s32 fd)
{
	CHECK(IsOpen && fd == FILE_ID);
	IsOpen = false;
	return IPC_SUCCESS;
}

s32 SeekFD(s32 fd, s32 offset, SeekMode origin)
{
	CHECK(IsOpen && fd == FILE_ID && origin == SeekSet);
	Position = (u32)offset;
	return offset;
}

s32 ReadFD(s32 fd, void* data, u32 length)
{
	CHECK(IsOpen && fd == FILE_ID && Position + length <= sizeof(File));
	if (ReadsLeft-- == 0)
		return IPC_EINVAL;

	memcpy(data, (const u8*)&File + Position, length);
	Position += length;
	return (s32)length;
}

void* AllocateOnHeap(s32 heapId, u32 size)
{
	static u8 blocks[MAX_BLOCKS][0x4000] ALIGNED(0x20);

	CHECK(heapId == KernelHeapId && BlockCount < MAX_BLOCKS && size <= sizeof(blocks[0]));
	return blocks[BlockCount++];
}

s32 FreeOnHeap(s32 heapId, void* pointer)
{
	CHECK(heapId == KernelHeapId && pointer != NULL && BlockCount != 0);
	BlockCount--;
	return IPC_SUCCESS;
}

s32 MapModuleMemory(MemorySection* section)
{
	CHECK_EQUAL(section->VirtualAddress, (u32)ModuleMemory);
	MappedCount++;
	return IPC_SUCCESS;
}

s32 MapKernelMemory(MemorySection* section)
{
	CHECK_EQUAL(section->VirtualAddress, (u32)ModuleMemory | 0x80000000);
	MappedCount++;
	return IPC_SUCCESS;
}

void DCFlushAll(void)
{
}

void ICInvalidateAll(void)
{
}

void AhbFlushFrom(AHBDEV type UNUSED)
{
}

void AhbFlushTo(AHBDEV type UNUSED)
{
}

int printk(const char* format UNUSED, ...)
{
	return 0;
}

void panic(const char* format UNUSED, ...)
{
	CHECK(!"panic");
	while (true) continue;
}

// the current thread has the highest priority, so the new one does not start
s32 YieldCurrentThread(ThreadQueue* queue UNUSED)
{
	CHECK(!"another thread runs");
	return 0;
}

u32* MemoryTranslationTable;
u32 DomainAccessControlTable[MAX_PROCESSES];
u32* HardwareRegistersAccessTable[MAX_PROCESSES];

void SetDomainAccessControlRegister(u32 value UNUSED)
{
}

u32 TlbInvalidate(void)
{
	return 0;
}

void FlushMemory(void)
{
}

// ---- tests

static void MakeFile(u32 processId)
{
	memset(&File, 0, sizeof(File));
	*(u32*)&File.Header.e_ident[EI_MAG0] = ELFMAGIC;
	*(u32*)&File.Header.e_ident[EI_CLASS] = IOSELFINFO;
	File.Header.e_machine = EM_ARM;
	File.Header.e_type = ET_EXEC;
	File.Header.e_version = 1;
	File.Header.e_phnum = ARRAY_LENGTH(File.Segments);

	// the modules of Nintendo have the note first
	File.Segments[0].p_type = PT_NOTE;
	File.Segments[0].p_offset = offsetof(ModuleFile, Note);
	File.Segments[0].p_filesz = sizeof(File.Note) + sizeof(File.Module);
	File.Note.n_descsz = sizeof(File.Module);
	File.Module.UserId = processId;
	File.Module.EntryPoint = (u32)ModuleMemory;
	File.Module.Priority = 0x40;
	File.Module.StackSize = 0x100;
	File.Module.StackAddress = THREAD_STACK;

	File.Segments[1].p_type = PT_LOAD;
	File.Segments[1].p_offset = offsetof(ModuleFile, Code);
	File.Segments[1].p_vaddr = (u32)ModuleMemory;
	File.Segments[1].p_paddr = (u32)ModuleMemory;
	File.Segments[1].p_filesz = CODE_SIZE;
	File.Segments[1].p_memsz = MEMORY_SIZE;
	File.Segments[1].p_flags = PF_X;
	memset(File.Code, 0x5A, sizeof(File.Code));
}

static s32 Launch(void)
{
	memset(ModuleMemory, UNTOUCHED, sizeof(ModuleMemory));
	MappedCount = 0;
	const s32 result = LaunchModule(MODULE_PATH);
	CHECK(!IsOpen);
	CHECK_EQUAL(BlockCount, 0);
	return result;
}

static u32 CountThreads(u32 processId)
{
	u32 count = 0;

	for (u32 index = 0; index < MAX_THREADS; index++)
		count += Threads[index].ThreadState != Unset && Threads[index].ProcessId == processId;
	return count;
}

static void TestLaunch(void)
{
	MakeFile(OH1Id);
	CHECK_EQUAL(Launch(), IPC_SUCCESS);
	CHECK_EQUAL(CountThreads(OH1Id), 1);
	CHECK_EQUAL(MappedCount, 3);
	CHECK_BYTES(ModuleMemory, File.Code, CODE_SIZE);
	for (u32 index = CODE_SIZE; index < MEMORY_SIZE; index++) CHECK_EQUAL(ModuleMemory[index], 0);

	// it runs already, so its memory is in use
	CHECK_EQUAL(Launch(), IPC_SUCCESS);
	CHECK_EQUAL(CountThreads(OH1Id), 1);
	CHECK_EQUAL(MappedCount, 0);
	for (u32 index = 0; index < MEMORY_SIZE; index++) CHECK_EQUAL(ModuleMemory[index], UNTOUCHED);

	// another module does not matter
	MakeFile(DIId);
	CHECK_EQUAL(Launch(), IPC_SUCCESS);
	CHECK_EQUAL(CountThreads(DIId), 1);
	CHECK_EQUAL(MappedCount, 3);
	CHECK_EQUAL(CurrentThread->ProcessId, 0);

	// a module that stopped can start again
	static const ThreadState ends[] = { Unset, Dead };
	for (u32 end = 0; end < ARRAY_LENGTH(ends); end++)
	{
		for (u32 index = 0; index < MAX_THREADS; index++)
		{
			if (Threads[index].ProcessId == DIId)
				Threads[index].ThreadState = ends[end];
		}
		CHECK_EQUAL(Launch(), IPC_SUCCESS);
		CHECK_EQUAL(MappedCount, 3);
	}
	MockCheckInterruptsAreEnabled();
}

static void TestErrors(void)
{
	// files that can not be read
	MakeFile(SDIId);
	for (u32 count = 0; count < 5; count++)
	{
		ReadsLeft = count;
		Launch();
		CHECK_EQUAL(CountThreads(SDIId), 0);
	}
	ReadsLeft = NO_FAILURE;

	File.Header.e_machine = EM_ARM + 1;
	CHECK_EQUAL(Launch(), IPC_EINVAL);
	CHECK_EQUAL(CountThreads(SDIId), 0);

	// a file without a note is only loaded
	MakeFile(SDIId);
	File.Segments[0].p_type = PT_NULL;
	CHECK_EQUAL(Launch(), IPC_SUCCESS);
	CHECK_EQUAL(CountThreads(SDIId), 0);
	CHECK_EQUAL(MappedCount, 3);
}

int main(void)
{
	CurrentThread = &Threads[0];
	CurrentThread->ThreadState = Running;
	CurrentThread->InitialPriority = MAX_PROCESS_PRIORITY;
	CurrentThread->Priority = MAX_PROCESS_PRIORITY;
	ReadsLeft = NO_FAILURE;

	TestLaunch();
	TestErrors();
	return TestFinish("launch_module");
}
