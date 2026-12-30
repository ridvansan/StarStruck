/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_ios - the kernel for ES: its syscalls, and sending it messages

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>

#define MAX_MOCK_MODULES 8

// what ES told the kernel, and what the kernel tells ES
typedef struct
{
	u32 IosVersion;
	u32 CoreClock;
	s32 LaunchResult;
	bool HasDi;

	char KernelPath[0x40];
	u32 KernelVersion;
	bool IsPpcStopped;
	char BinaryPath[0x40];
	char ModulePaths[MAX_MOCK_MODULES][0x40];
	u32 ModuleCount;

	u32 PpcUserId;
	u16 PpcGroupId;
	bool HasPpcAhbAccess;
	u8 IpcRights[12];
	u32 IpcRightsCount;
	u32 DiCommand[2];

	bool IsTimerRunning;
	u32 TimerSeconds;
} MockIos;

extern MockIos Kernel;

// an empty nand and a console that was just turned on
void EsReset(void);
// Runs ES until it waits for its first message
void EsStart(void);
// What happens when IOS is reloaded: everything that ES had open is gone, the nand stays.
// When ES started another kernel by itself this has to be the next call
void EsStop(void);

s32 EsOpenPath(const char* path, u32 userId);
s32 EsOpen(u32 userId);
s32 EsClose(s32 handle);
s32 EsIoctlv(s32 handle, u32 command, u32 inputCount, u32 ioCount, IoctlvMessageData* vectors);
s32 EsSendRequest(const IpcRequest* request);
void EsSendTimer(void);

// Checks that nothing is left of commands that are finished. The open contents and the keys are the ones that should be there
void EsCheckResources(u32 transferCount, u32 openFileCount, u32 keyCount);
// after this many allocations there is no memory left, -1 to never run out
void EsSetAllocationLimit(u32 count);
bool EsHadNoMemory(void);
// the biggest number of bytes ES used of its stack
u32 EsGetStackUse(void);
