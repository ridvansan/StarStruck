/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usbeth - Wii USB LAN Adapter ASIX AX88772 (/dev/net/usbeth/top) internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>
#include <ios/usbeth.h>

#define USBETH_FD_HANDLE 1

typedef struct
{
	s32 QueueId;
	s32 UsbFd;
	bool Initialized;
	bool LinkUp;
	u8 PhyAddr;
	u8 MacAddr[6];
	u32 TxCount;
	u32 RxCount;
} UsbEthState;

s32 UsbEthInit(UsbEthState* state, void** queueBuf, u32 queueLen);
void UsbEthProcessMessage(UsbEthState* state, IpcMessage* message);
