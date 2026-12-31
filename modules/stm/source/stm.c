/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	stm - State Transition Manager (/dev/stm/immediate & /dev/stm/eventhook)

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/ipc.h>
#include <ios/printk.h>
#include <ios/syscalls.h>
#include <string.h>

#include "stm.h"

#ifndef STM_TEST_BUILD
static StmState _stmState;
static void* _stmQueueBuffer[16] ALIGNED(16);
#endif

static void DeliverHardwareEvent(StmState* state, u32 eventMask)
{
	IpcMessage* hookMsg = state->EventHookMessage;
	if (hookMsg == NULL)
		return;

	state->EventHookMessage = NULL;

	IoctlMessage* ioctl = &hookMsg->Request.Message.Ioctl;
	if (ioctl->IoBuffer != NULL && ioctl->IoLength >= sizeof(u32))
	{
		*(u32*)ioctl->IoBuffer = eventMask;
		OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
	}

	OSResourceReply(hookMsg, IPC_SUCCESS);
}

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, STM_IMMEDIATE_PATH) == 0)
		return STM_FD_IMMEDIATE;

	if (strcmp(path, STM_EVENTHOOK_PATH) == 0)
		return STM_FD_EVENTHOOK;

	return IPC_ENOENT;
}

static s32 HandleClose(StmState* state, const IpcRequest* request)
{
	if (request->FileDescriptor == STM_FD_EVENTHOOK)
	{
		DeliverHardwareEvent(state, 0);
		return IPC_SUCCESS;
	}

	if (request->FileDescriptor == STM_FD_IMMEDIATE)
		return IPC_SUCCESS;

	return IPC_EINVAL;
}

static s32 HandleEventHookIoctl(StmState* state, IpcMessage* message, bool* isAsync)
{
	const IoctlMessage* ioctl = &message->Request.Message.Ioctl;
	if (ioctl->Ioctl != IOCTL_STM_EVENTHOOK)
		return STM_EINVAL;

	if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(u32))
		return STM_EINVAL;

	if (state->EventHookMessage != NULL)
		return IPC_EEXIST;

	state->EventHookMessage = message;
	*isAsync = true;
	return IPC_SUCCESS;
}

static s32 HandleImmediateIoctl(StmState* state, IpcMessage* message)
{
	const IoctlMessage* ioctl = &message->Request.Message.Ioctl;

	switch (ioctl->Ioctl)
	{
		case IOCTL_STM_HOTRESET:
		case IOCTL_STM_HOTRESET_FOR_PD:
			StmTriggerHotReset();
			return IPC_SUCCESS;

		case IOCTL_STM_SHUTDOWN:
			StmTriggerShutdown(state);
			return IPC_SUCCESS;

		case IOCTL_STM_IDLEMODE:
		{
			u32 config = 0;
			if (ioctl->InputBuffer != NULL && ioctl->InputLength >= sizeof(u32))
				config = *(const u32*)ioctl->InputBuffer;
			StmTriggerIdleMode(state, config);
			return IPC_SUCCESS;
		}

		case IOCTL_STM_WAKEUP:
			StmTriggerWakeup(state);
			return IPC_SUCCESS;

		case IOCTL_STM_GET_IDLEMODE:
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(u32))
				return STM_EINVAL;

			*(u32*)ioctl->IoBuffer = state->IsIdle ? 1 : 0;
			OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			return IPC_SUCCESS;

		case IOCTL_STM_RELEASE_EH:
			if (state->EventHookMessage == NULL)
				return STM_ENOHANDLER;
			DeliverHardwareEvent(state, 0);
			return IPC_SUCCESS;

		case IOCTL_STM_READ_DDR_REG:
			if (ioctl->IoBuffer != NULL && ioctl->IoLength >= sizeof(u32))
			{
				*(u32*)ioctl->IoBuffer = 0;
				OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			}
			return IPC_SUCCESS;

		case IOCTL_STM_VIDIMMING:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(StmDimmingRequest) ||
			    ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(StmDimmingReply))
				return STM_EINVAL;

			// The caller can use the same buffer for both
			const StmDimmingRequest request = *(const StmDimmingRequest*)ioctl->InputBuffer;
			StmSetViDimming(&request, (StmDimmingReply*)ioctl->IoBuffer);
			OSDCFlushRange(ioctl->IoBuffer, sizeof(StmDimmingReply));
			return IPC_SUCCESS;
		}

		case IOCTL_STM_LEDFLASH:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(u32))
				return STM_EINVAL;

			u32 pattern = *(const u32*)ioctl->InputBuffer;
			StmApplyLedFlash(state, pattern);
			return IPC_SUCCESS;
		}

		case IOCTL_STM_LEDMODE:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(u32))
				return STM_EINVAL;

			u32 mode = *(const u32*)ioctl->InputBuffer;
			if (mode > STM_LED_BRIGHT)
				return STM_EINVAL;

			StmApplyLedMode(state, mode);
			return IPC_SUCCESS;
		}

		case IOCTL_STM_READVER:
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(u32))
				return STM_EINVAL;

			*(u32*)ioctl->IoBuffer = STM_VERSION;
			OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			return IPC_SUCCESS;

		case IOCTL_STM_WRITEDMCU:
			return IPC_SUCCESS;

		default:
			return STM_EINVAL;
	}
}

static s32 HandleIoctl(StmState* state, IpcMessage* message, bool* isAsync)
{
	if (message->Request.FileDescriptor == STM_FD_EVENTHOOK)
		return HandleEventHookIoctl(state, message, isAsync);

	if (message->Request.FileDescriptor == STM_FD_IMMEDIATE)
		return HandleImmediateIoctl(state, message);

	return IPC_EINVAL;
}

s32 StmInit(StmState* state, void** queueBuffer, u32 queueLength)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	state->LedTimerId = -1;

	s32 ret = OSCreateMessageQueue(queueBuffer, queueLength);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSCreateTimer(0, 0, state->QueueId, STM_MSG_LED_TIMER);
	if (ret >= 0)
	{
		state->LedTimerId = ret;
		OSStopTimer(state->LedTimerId);
	}

	StmHardwareInit(state);

	ret = OSRegisterResourceManager(STM_IMMEDIATE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	ret = OSRegisterResourceManager(STM_EVENTHOOK_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	// Register and enable Power (GPIO1) and Reset (RESET) hardware interrupts
	if (OSRegisterEventHandler(IRQ_GPIO1, state->QueueId, STM_MSG_IRQ_POWER) == IPC_SUCCESS)
		OSClearAndEnableEvent(IRQ_GPIO1);

	if (OSRegisterEventHandler(IRQ_RESET, state->QueueId, STM_MSG_IRQ_RESET) == IPC_SUCCESS)
		OSClearAndEnableEvent(IRQ_RESET);

	return IPC_SUCCESS;
}

void StmProcessMessage(StmState* state, void* rawMessage)
{
	if (rawMessage == STM_MSG_IRQ_POWER)
	{
		// Broadway can't handle the event in idle mode
		if (state->IsIdle)
			StmTriggerWakeup(state);
		else
			DeliverHardwareEvent(state, STM_EVENT_POWER);
		OSClearAndEnableEvent(IRQ_GPIO1);
		return;
	}

	if (rawMessage == STM_MSG_IRQ_RESET)
	{
		DeliverHardwareEvent(state, STM_EVENT_RESET);
		OSClearAndEnableEvent(IRQ_RESET);
		return;
	}

	if (rawMessage == STM_MSG_LED_TIMER)
	{
		StmHandleLedTimerTick(state);
		return;
	}

	IpcMessage* message = (IpcMessage*)rawMessage;
	bool isAsync = false;
	s32 result = IPC_EINVAL;

	switch (message->Request.Command)
	{
		case IOS_OPEN:
			result = HandleOpen(&message->Request);
			break;
		case IOS_CLOSE:
			result = HandleClose(state, &message->Request);
			break;
		case IOS_IOCTL:
			result = HandleIoctl(state, message, &isAsync);
			break;
		default:
			result = STM_EINVAL;
			break;
	}

	if (!isAsync || result < 0)
		OSResourceReply(message, result);
}

#ifndef STM_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: STM: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = StmInit(&_stmState, _stmQueueBuffer, sizeof(_stmQueueBuffer) / sizeof(_stmQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		void* rawMessage = NULL;
		ret = OSReceiveMessage(_stmState.QueueId, &rawMessage, 0);
		if (ret < 0)
			continue;

		StmProcessMessage(&_stmState, rawMessage);
	}

	return 0;
}
#endif
