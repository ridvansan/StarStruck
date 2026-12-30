/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_ios - the kernel for OH1: its syscalls and threads, and sending it messages

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <ios/ipc.h>
#include <types.h>

#define OH1_HUB_HANDLE     0x7FFF
#define OH1_MAX_VECTORS    7
#define OH1_NO_LIMIT       ((u32) - 1)
#define OH1_DEFAULT_FRAMES 2000

typedef struct
{
	IpcMessage Message; // has to be the first
	IoctlvMessageData Vectors[OH1_MAX_VECTORS];
	bool IsPending;
	s32 Result;
} Oh1Request;

// Starts the driver, and runs it until it waits for messages. Connect the devices first
void Oh1Start(void);
// Checks that the driver used nothing but its own memory and has no request left
void Oh1Stop(void);
// The biggest number of stack bytes of all runs, of the main thread or of the one that handles the interrupts
u32 Oh1GetStackUse(bool isWorker);
bool Oh1IsRunning(void);
// when it is not 0 the controller also runs while the driver is busy, every value gives another order
void Oh1SetInterruptions(u32 seed);
// after this number of allocations there is no memory left
void Oh1SetAllocationLimit(u32 count);
u32 Oh1GetBlockCount(void);
// true when the caches were written back for all of this memory since the last request was sent
bool Oh1WasFlushed(const void* address, u32 size);

void Oh1RunFrames(u32 count);
void Oh1Send(Oh1Request* request);
// Runs until the driver replied
s32 Oh1Wait(Oh1Request* request);

s32 Oh1Open(const char* path);
s32 Oh1Close(s32 handle);
s32 Oh1Ioctl(s32 handle, u32 command, void* output, u32 length);
void Oh1PrepareIoctlv(Oh1Request* request, s32 handle, u32 command, u32 inputCount, u32 ioCount);

// for the controller: is this in a block of the heap of the driver, or in the table of interrupt endpoints
bool KernelIsAllocated(const void* address, u32 size);
