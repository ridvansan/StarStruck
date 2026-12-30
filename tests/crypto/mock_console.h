/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_console - the heap, queues, crypto engines and keys that iosc needs

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include <ios/ipc.h>

#include "crypto/iosc_ecdh.h"

// what is burned into the console
typedef struct
{
	const u8* NgPrivateKey;
	const u8* RngSeed;
	u32 BootCount;
	const char* MsName;
	const char* CaName;
	const char* NgName;
	u32 NgKeyId;
	const u8* NgSignature;
} MockConsole;

// starts iosc like the kernel does
void MockStart(const MockConsole* console);
void MockSetProcess(u32 processId);
// makes the next requests to the aes and sha engine fail
void MockSetBrokenEngines(bool broken);
// the last disc cluster that was given to the sha engine, it is not checked here
const IoctlvMessageData* MockGetDiscRequest(void);
// Everything a syscall takes it has to give back: heap memory, the lock of iosc and temporary keys
void MockCheckResources(void);
// the biggest number of bytes used on the stack of iosc, more than IOSC_STACK_SIZE is an overflow
u32 MockGetIoscStackUse(void);

#define IOSC_STACK_SIZE 0x1000
