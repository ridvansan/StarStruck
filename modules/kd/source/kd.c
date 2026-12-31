/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	kd - WiiConnect24 (/dev/net/kd/request & /dev/net/kd/time) resource manager

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/keyring.h>
#include <ios/printk.h>
#include <ios/syscalls.h>
#include <string.h>

#include "kd.h"

#ifndef KD_TEST_BUILD
static KdState _kdState;
static void* _kdQueueBuffer[16] ALIGNED(16);
#endif

static void WriteU32(void* dst, u32 offset, u32 value)
{
	memcpy((u8*)dst + offset, &value, sizeof(value));
}

static void WriteS32(void* dst, u32 offset, s32 value)
{
	memcpy((u8*)dst + offset, &value, sizeof(value));
}

static void WriteU64(void* dst, u32 offset, u64 value)
{
	memcpy((u8*)dst + offset, &value, sizeof(value));
}

static u64 ReadU64(const void* src, u32 offset)
{
	u64 value = 0;
	memcpy(&value, (const u8*)src + offset, sizeof(value));
	return value;
}

static u32 ReadU32(const void* src, u32 offset)
{
	u32 value = 0;
	memcpy(&value, (const u8*)src + offset, sizeof(value));
	return value;
}

// Moves the start of the clock to the last whole second and returns it
static u64 UpdateUtc(KdState* state)
{
	const u32 seconds = (OSGetTimerValue() - state->UtcBaseTimerTick) / KD_TIMER_TICKS_PER_SEC;

	state->UtcBaseSeconds += seconds;
	state->UtcBaseTimerTick += seconds * KD_TIMER_TICKS_PER_SEC;
	return state->UtcBaseSeconds;
}

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, KD_REQUEST_PATH) == 0)
		return KD_FD_REQUEST;

	if (strcmp(path, KD_TIME_PATH) == 0)
		return KD_FD_TIME;

	return IPC_ENOENT;
}

static s32 HandleClose(const IpcRequest* request)
{
	if (request->FileDescriptor != KD_FD_REQUEST && request->FileDescriptor != KD_FD_TIME)
		return IPC_EINVAL;
	return IPC_SUCCESS;
}

static s32 HandleTimeIoctl(KdState* state, const IoctlMessage* ioctl)
{
	void* out = ioctl->IoBuffer;
	u32 outLen = ioctl->IoLength;
	const void* in = ioctl->InputBuffer;
	u32 inLen = ioctl->InputLength;

	switch (ioctl->Ioctl)
	{
		case IOCTL_KD_GET_UTC_TIME:
		{
			if (out == NULL || outLen < sizeof(KdTimeResponse))
				return IPC_EINVAL;

			memset(out, 0, outLen);
			if (!state->UtcInitialized)
			{
				WriteS32(out, 0, KD_ERR_NOT_READY);
				OSDCFlushRange(out, outLen);
				return IPC_SUCCESS;
			}

			WriteS32(out, 0, KD_OK);
			WriteU64(out, 4, UpdateUtc(state));
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_SET_UTC_TIME:
		{
			if (in == NULL || inLen < 12 || out == NULL || outLen < sizeof(s32))
				return IPC_EINVAL;

			u64 utc = ReadU64(in, 0);
			u32 bias = ReadU32(in, 8);
			if (utc < KD_UTC_MIN || utc > KD_UTC_MAX)
			{
				WriteS32(out, 0, KD_ERR_INVALID);
				OSDCFlushRange(out, outLen);
				return IPC_SUCCESS;
			}

			state->UtcBaseSeconds = utc;
			state->UtcBaseTimerTick = OSGetTimerValue();
			state->UtcBias = bias;
			state->UtcInitialized = true;

			WriteS32(out, 0, KD_OK);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_UNDEF_16:
		{
			if (out != NULL && outLen >= sizeof(s32))
			{
				WriteS32(out, 0, KD_ERR_UNSUPPORTED);
				OSDCFlushRange(out, outLen);
			}
			return KD_ERR_UNSUPPORTED;
		}

		case IOCTL_KD_SET_RTC_COUNTER:
		{
			if (in == NULL || inLen < sizeof(u64) || out == NULL || outLen < sizeof(s32))
				return IPC_EINVAL;

			u64 delta = ReadU64(in, 0);
			state->RtcCounter += delta;
			if (state->UtcInitialized)
				state->UtcBaseSeconds += delta;

			WriteS32(out, 0, KD_OK);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		default:
			return IPC_EINVAL;
	}
}

static s32 HandleRequestIoctl(KdState* state, const IoctlMessage* ioctl)
{
	void* out = ioctl->IoBuffer;
	u32 outLen = ioctl->IoLength;
	const void* in = ioctl->InputBuffer;
	u32 inLen = ioctl->InputLength;

	switch (ioctl->Ioctl)
	{
		case IOCTL_KD_SUSPEND_SCHEDULER:
		case IOCTL_KD_TRY_SUSPEND_SCHEDULER:
		{
			if (out == NULL || outLen < sizeof(s32))
				return IPC_EINVAL;
			state->SchedulerSuspended = true;
			WriteS32(out, 0, KD_OK);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_RESUME_SCHEDULER:
		{
			if (out == NULL || outLen < sizeof(s32))
				return IPC_EINVAL;
			state->SchedulerSuspended = false;
			WriteS32(out, 0, KD_OK);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_GET_TIME_TRIGGERS:
		{
			if (out == NULL || outLen < 12)
				return IPC_EINVAL;
			memset(out, 0, outLen);
			WriteS32(out, 0, KD_OK);
			WriteU32(out, 4, state->DownloadTriggerMinute);
			WriteU32(out, 8, state->MailTriggerMinute);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_STARTUP_SOCKET:
		{
			if (out == NULL || outLen < 8)
				return IPC_EINVAL;
			state->SocketStarted = true;
			WriteS32(out, 0, KD_OK);
			WriteS32(out, 4, 0);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_CLEANUP_SOCKET:
		{
			if (out == NULL || outLen < 8)
				return IPC_EINVAL;
			state->SocketStarted = false;
			WriteS32(out, 0, KD_OK);
			WriteS32(out, 4, 0);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_GENERATE_USER_ID:
		{
			if (out == NULL || outLen < 16)
				return IPC_EINVAL;

			if (!state->UserIdGenerated)
			{
				u32 ngId = 0x04030201U;
				OSGetIOSCData(KEYRING_CONST_NG_ID, &ngId);
				state->UserId = (0x0001000000000000ULL | (u64)ngId);
				state->UserIdGenerated = true;
			}

			memset(out, 0, outLen);
			WriteS32(out, 0, KD_OK);
			WriteU64(out, 4, state->UserId);
			WriteU32(out, 12, state->UserIdRegistered ? 1U : 0U);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_REGISTER_USER_ID:
		{
			if (out == NULL || outLen < 8)
				return IPC_EINVAL;
			state->UserIdRegistered = state->UserIdGenerated;
			WriteS32(out, 0, state->UserIdGenerated ? KD_OK : KD_ERR_NOT_READY);
			WriteU32(out, 4, 0);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_GET_SCHEDULER_STAT:
		{
			if (out == NULL || outLen < 16)
				return IPC_EINVAL;
			memset(out, 0, outLen);
			WriteS32(out, 0, KD_OK);
			WriteU32(out, 4, state->SchedulerSuspended ? 1U : 0U);
			WriteU32(out, 8, state->SocketStarted ? 1U : 0U);
			WriteU32(out, 12, 0);
			OSDCFlushRange(out, outLen);
			return IPC_SUCCESS;
		}

		case IOCTL_KD_SHUTDOWN_EVENT:
		{
			if (in == NULL || inLen < sizeof(u32))
				return IPC_EINVAL;
			u32 eventType = ReadU32(in, 0);
			state->LastShutdownEvent = eventType;
			if (eventType != 3U)
			{
				state->SchedulerSuspended = true;
				state->SocketStarted = false;
			}
			if (out != NULL && outLen >= sizeof(s32))
			{
				WriteS32(out, 0, KD_OK);
				OSDCFlushRange(out, outLen);
			}
			return IPC_SUCCESS;
		}

		default:
			return IPC_EINVAL;
	}
}

s32 KdInit(KdState* state, void** queueBuf, u32 queueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	state->DownloadTriggerMinute = 15U;
	state->MailTriggerMinute = 30U;

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSCreateTimer(KD_CLOCK_PERIOD, KD_CLOCK_PERIOD, state->QueueId, KD_MSG_CLOCK);
	if (ret < 0)
		return ret;

	ret = OSRegisterResourceManager(KD_REQUEST_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	ret = OSRegisterResourceManager(KD_TIME_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void KdProcessMessage(KdState* state, void* rawMessage)
{
	if (rawMessage == KD_MSG_CLOCK)
	{
		UpdateUtc(state);
		return;
	}

	IpcMessage* message = (IpcMessage*)rawMessage;
	s32 result = IPC_EINVAL;
	switch (message->Request.Command)
	{
		case IOS_OPEN:
			result = HandleOpen(&message->Request);
			break;
		case IOS_CLOSE:
			result = HandleClose(&message->Request);
			break;
		case IOS_IOCTL:
			if (message->Request.FileDescriptor == KD_FD_TIME)
				result = HandleTimeIoctl(state, &message->Request.Message.Ioctl);
			else if (message->Request.FileDescriptor == KD_FD_REQUEST)
				result = HandleRequestIoctl(state, &message->Request.Message.Ioctl);
			break;
		default:
			result = IPC_EINVAL;
			break;
	}

	OSResourceReply(message, result);
}

#ifndef KD_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: KD: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = KdInit(&_kdState, _kdQueueBuffer, sizeof(_kdQueueBuffer) / sizeof(_kdQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		void* message = NULL;
		ret = OSReceiveMessage(_kdState.QueueId, &message, 0);
		if (ret < 0 || message == NULL)
			continue;

		KdProcessMessage(&_kdState, message);
	}

	return 0;
}
#endif
