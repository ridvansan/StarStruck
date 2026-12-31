/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ncd - Network Configuration Device (/dev/net/ncd/manage) internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>
#include <ios/ncd.h>

#define NCD_FD_HANDLE 1

typedef struct
{
	s32 QueueId;
	bool ConfigLoaded;
	bool WirelessLocked;
	u32 WirelessLockId;
	u32 NextLockId;
	u32 LinkStatus;
	u8 WirelessMac[NCD_MAC_ADDRESS_SIZE];
	u8 ConfigData[NCD_CONFIG_SIZE] ALIGNED(32);
} NcdState;

s32 NcdInit(NcdState* state, void** queueBuf, u32 queueLen);
void NcdProcessMessage(NcdState* state, IpcMessage* message);
