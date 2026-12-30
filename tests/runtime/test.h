/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	test runtime - checks and output for test programs

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

// A failed check is printed and counted, the test goes on
#define CHECK(condition) TestCheck((condition), #condition, __FILE__, __LINE__)
#define CHECK_EQUAL(actual, expected) \
	TestCheckEqual((s32)(actual), (s32)(expected), #actual, __FILE__, __LINE__)
#define CHECK_BYTES(actual, expected, size) \
	TestCheckBytes((actual), (expected), (size), #actual, __FILE__, __LINE__)

void TestCheck(bool passed, const char* text, const char* file, s32 line);
void TestCheckEqual(s32 actual, s32 expected, const char* text, const char* file, s32 line);
void TestCheckBytes(const void* actual, const void* expected, u32 size, const char* text, const char* file, s32 line);
void TestPrint(const char* format, ...) __attribute__((format(printf, 1, 2)));

// the biggest number of stack bytes that was in use since TestResetStackUse
void TestResetStackUse(void);
u32 TestGetStackUse(void);
// instructions executed since the program started, in thousands
u32 TestGetInstructionCount(void);

// A test that takes long can be split into parts that run at the same time. This is true for the part that was
// chosen on the command line of armsim, and for every part when there was none
bool TestIsPart(const char* name);

// prints the result, the return value is the exit code of main. A test without checks fails
int TestFinish(const char* name);
