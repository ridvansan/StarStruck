/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	hardware_test - the syscalls that change the hardware or the values of the kernel

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>

#include "core/gpio.h"
#include "core/hollywood.h"
#include "memory/ahb.h"
#include "memory/memory.h"
#include "peripherals/discInterface.h"
#include "runtime/mock_kernel.h"
#include "runtime/test.h"
#include "scheduler/threads.h"
#include "utils/utils.h"

static ThreadInfo Thread;
ThreadInfo* CurrentThread = &Thread;

// the parts of memory.c that use the coprocessor
void _dc_flush(void)
{
}

void _dc_flush_entries(const void* start UNUSED, int count UNUSED)
{
}

void _ahb_flush_from(AHBDEV device UNUSED)
{
}

void FlushMemory(void)
{
}

typedef s32 (*SetFunction)(bool isEnabled);
typedef bool (*GetFunction)(void);

static s32 SetDiReset(bool isEnabled)
{
	return isEnabled ? AssertDiReset() : DeassertDiReset();
}

// isInverted is for a bit that is cleared to turn something on
static void CheckSwitch(u32 address, u32 bit, bool isInverted, SetFunction set, GetFunction get)
{
	const u32 others[] = { 0, 0xFFFFFFFF, 0x5A5A5A5A, 0xA5A5A5A5 };

	for (u32 index = 0; index < ARRAY_LENGTH(others) * 2; index++)
	{
		const u32 other = others[index / 2] & ~bit;
		const bool isEnabled = index % 2;
		const u32 expected = isEnabled != isInverted ? other | bit : other;

		// from both values of the bit
		write32(address, other);
		CHECK_EQUAL(set(isEnabled), IPC_SUCCESS);
		CHECK_EQUAL(read32(address), expected);
		write32(address, other | bit);
		CHECK_EQUAL(set(isEnabled), IPC_SUCCESS);
		CHECK_EQUAL(read32(address), expected);
		if (get != NULL)
			CHECK_EQUAL(get(), isEnabled);
	}

	// nobody else can use it
	for (u32 processId = 0; processId < MAX_PROCESSES; processId++)
	{
		if (processId == DIId)
			continue;

		Thread.ProcessId = processId;
		for (u32 value = 0; value < 2; value++)
		{
			write32(address, value ? 0xFFFFFFFF : 0);
			CHECK_EQUAL(set(true), IPC_EACCES);
			CHECK_EQUAL(set(false), IPC_EACCES);
			CHECK_EQUAL(read32(address), value ? 0xFFFFFFFF : 0);
			if (get != NULL)
				CHECK(!get());
		}
	}
	Thread.ProcessId = DIId;
	MockCheckInterruptsAreEnabled();
}

// the addresses and bits are the documented ones, so that a wrong define does not go unnoticed
static void TestDiscInterface(void)
{
	Thread.ProcessId = DIId;
	CheckSwitch(0x0D800194, 1 << 10, true, SetDiReset, IsDiResetAsserted);
	CheckSwitch(0x0D8000E0, 1 << 4, true, SetDiSpinup, NULL);
	CheckSwitch(0x0D800180, 1 << 21, false, SetDvdReadDisable, GetDvdReadDisable);
	CheckSwitch(0x0D800070, 1 << 4, false, SetEnableAhbPi2Di, GetEnableAhbPi2Di);
}

static void TestDebugPort(void)
{
	write32(HW_GPIO1OUT, 0xFFFFFFFF);
	OutputDebugPort(0xA5);
	CHECK_EQUAL(read32(HW_GPIO1OUT), 0xFFA5FFFF);
	write32(HW_GPIO1OUT, 0);
	OutputDebugPort(0x5A);
	CHECK_EQUAL(read32(HW_GPIO1OUT), 0x005A0000);
	MockCheckInterruptsAreEnabled();
}

static void TestSecondKernelFlavor(void)
{
	u32 type = 0;
	u16 unknown = 0xEEEE;

	CHECK_EQUAL(GetSecondKernelFlavor(&type, &unknown), IPC_SUCCESS);
	CHECK_EQUAL(type, 1);
	CHECK_EQUAL(unknown, 0);

	type = 0;
	MockSetProtectedMemory(NULL, 0, &unknown, sizeof(unknown));
	CHECK_EQUAL(GetSecondKernelFlavor(&type, &unknown), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, &type, sizeof(type));
	CHECK_EQUAL(GetSecondKernelFlavor(&type, &unknown), IPC_EINVAL);
	CHECK_EQUAL(type, 0);
	MockSetProtectedMemory(NULL, 0, NULL, 0);
}

static void TestIosVersion(void)
{
	Thread.ProcessId = ESId;
	CHECK_EQUAL(SetIosVersion(0x003A1820), IPC_SUCCESS);
	CHECK_EQUAL(GetIosVersion(), 0x003A1820);
	CHECK_EQUAL(read32(0x3140), 0x003A1820);

	Thread.ProcessId = DIId;
	CHECK_EQUAL(SetIosVersion(0), IPC_EACCES);
	CHECK_EQUAL(GetIosVersion(), 0);
	CHECK_EQUAL(read32(0x3140), 0x003A1820);
}

int main(void)
{
	TestDiscInterface();
	TestDebugPort();
	TestSecondKernelFlavor();
	TestIosVersion();
	return TestFinish("hardware");
}
