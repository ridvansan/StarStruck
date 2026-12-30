/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_access - checks if a process can use a key or memory

	Copyright (C) 2021	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/errno.h>

#include "crypto/keyring.h"
#include "memory/memory.h"
#include "scheduler/threads.h"

static inline s32 IOSC_CheckCurrentProcessOwnsKey(u32 keyHandle)
{
	if (keyHandle == RSA4096_ROOTKEY)
		return IPC_SUCCESS;

	u32 ownerProcess = 0;
	s32 ret = Keyring_GetKeyOwnerProcess(keyHandle, &ownerProcess);
	if (ret != IPC_SUCCESS)
		return ret;

	if (((1 << (CurrentThread->ProcessId & 0xff)) & ownerProcess) == 0)
		return IOSC_EACCES;

	return IPC_SUCCESS;
}
static inline s32 IOSC_CheckCurrentProcessCanRead(const void* ptr, u32 size)
{
	return CheckMemoryPointer(ptr, size, 3, CurrentThread->ProcessId, 0);
}
static inline s32 IOSC_CheckCurrentProcessCanReadWrite(const void* ptr, u32 size)
{
	return CheckMemoryPointer(ptr, size, 4, CurrentThread->ProcessId, 0);
}
