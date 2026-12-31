/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	kd - WiiConnect24 (/dev/net/kd/request, /dev/net/kd/time) internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>
#include <ios/kd.h>

#define KD_FD_REQUEST 1
#define KD_FD_TIME    2

typedef struct
{
	s32 QueueId;
	bool UtcInitialized;
	u64 UtcBaseSeconds;
	u32 UtcBaseTimerTick;
	u32 UtcBias;
	u64 RtcCounter;
	bool SchedulerSuspended;
	bool SocketStarted;
	u32 DownloadTriggerMinute;
	u32 MailTriggerMinute;
	u64 UserId;
	bool UserIdGenerated;
	bool UserIdRegistered;
	u32 LastShutdownEvent;
} KdState;

s32 KdInit(KdState* state, void** queueBuf, u32 queueLen);
void KdProcessMessage(KdState* state, IpcMessage* message);
