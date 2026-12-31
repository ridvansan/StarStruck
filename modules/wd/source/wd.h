/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	wd - Wireless Driver Management (/dev/net/wd/command) internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>
#include <ios/wd.h>

#define WD_FD_HANDLE 1
#define WD_MAX_BSS   8U

typedef struct
{
	s32 QueueId;
	u32 Mode;
	u32 LinkState;
	u32 BssCount;
	WdBssInfo BssList[WD_MAX_BSS];
} WdState;

s32 WdInit(WdState* state, void** queueBuf, u32 queueLen);
void WdProcessMessage(WdState* state, IpcMessage* message);
