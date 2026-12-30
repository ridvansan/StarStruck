/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	test runtime - checks and output for test programs

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <stdarg.h>
#include <string.h>
#include <vsprintf.h>

#include "runtime/test.h"

// the commands of armsim
enum
{
	CommandPrint = 0x04,
	CommandResetStackUse = 0x100,
	CommandGetStackUse = 0x101,
	CommandGetInstructionCount = 0x102,
	CommandIsPart = 0x103,
};

u32 SimulatorCall(u32 command, const void* argument);

static u32 checkCount = 0;
static u32 failureCount = 0;

void TestPrint(const char* format, ...)
{
	static char buffer[0x400];
	va_list args;

	va_start(args, format);
	vsnprintf(buffer, sizeof(buffer), format, args);
	va_end(args);
	SimulatorCall(CommandPrint, buffer);
}

void TestCheck(bool passed, const char* text, const char* file, s32 line)
{
	checkCount++;
	if (passed)
		return;

	failureCount++;
	TestPrint("%s:%d: failed: %s\n", file, line, text);
}

void TestCheckEqual(s32 actual, s32 expected, const char* text, const char* file, s32 line)
{
	checkCount++;
	if (actual == expected)
		return;

	failureCount++;
	TestPrint("%s:%d: %s is %d, expected %d\n", file, line, text, actual, expected);
}

void TestCheckBytes(const void* actual, const void* expected, u32 size, const char* text, const char* file, s32 line)
{
	checkCount++;
	for (u32 index = 0; index < size; index++)
	{
		const u8 value = ((const u8*)actual)[index];
		const u8 wanted = ((const u8*)expected)[index];
		if (value == wanted)
			continue;

		failureCount++;
		TestPrint("%s:%d: %s differs at 0x%x: 0x%02x, expected 0x%02x\n", file, line, text, index, value, wanted);
		return;
	}
}

void TestResetStackUse(void)
{
	SimulatorCall(CommandResetStackUse, NULL);
}

u32 TestGetStackUse(void)
{
	return SimulatorCall(CommandGetStackUse, NULL);
}

u32 TestGetInstructionCount(void)
{
	return SimulatorCall(CommandGetInstructionCount, NULL);
}

bool TestIsPart(const char* name)
{
	return SimulatorCall(CommandIsPart, name) != 0;
}

int TestFinish(const char* name)
{
	TestPrint("%s: %u checks, %u failed\n", name, checkCount, failureCount);
	return checkCount != 0 && failureCount == 0 ? 0 : 1;
}
