/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	di - Disc Interface (/dev/di) resource manager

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

#include "di.h"

#ifndef DI_TEST_BUILD
static DiState _diState;
static void* _diQueueBuffer[16] ALIGNED(16);
static void* _diIrqQueueBuffer[8] ALIGNED(16);
#endif

static bool IsUnencryptedRangeAllowed(u64 offset, u32 length)
{
	// Standard Wii unencrypted disc regions:
	// 1. Disc header & partition info table: 0x00000000..0x00050000
	// 2. Disc region/debug header around 0x00050000 or GC/diagnostic areas when DVD unlocked
	if (offset + length <= 0x00050000ULL)
		return true;

	// If DVD video / raw read is not disabled, allow reading raw sectors
	if (!OSGetDvdReadDisable())
		return true;

	return false;
}

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, DI_DEVICE_PATH) == 0)
		return DI_FD_HANDLE;

	return IPC_ENOENT;
}

static s32 HandleClose(DiState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != DI_FD_HANDLE)
		return IPC_EINVAL;

	if (state->CoverCloseWaitMsg != NULL)
	{
		IpcMessage* waitMsg = state->CoverCloseWaitMsg;
		state->CoverCloseWaitMsg = NULL;
		OSRegisterEventHandler(IRQ_DI, state->IrqQueueId, DI_MSG_IRQ);
		OSResourceReply(waitMsg, DI_RESULT_BREAK);
	}

	return IPC_SUCCESS;
}

static s32 HandleIoctl(DiState* state, IpcMessage* message, bool* isAsync)
{
	const IoctlMessage* ioctl = &message->Request.Message.Ioctl;
	const u32* in = (const u32*)ioctl->InputBuffer;
	u32* out = (u32*)ioctl->IoBuffer;

	if (message->Request.FileDescriptor != DI_FD_HANDLE)
		return IPC_EINVAL;

	if (in == NULL || ioctl->InputLength < DI_COMMAND_BUFFER_SIZE)
		return DI_RESULT_INVALID;

	switch (ioctl->Ioctl)
	{
		case IOCTL_DI_INQUIRY:
		{
			if (out == NULL || ioctl->IoLength < DI_COMMAND_BUFFER_SIZE)
				return DI_RESULT_INVALID;
			return DiExecuteDmaRead(state, DI_CMD_INQUIRY, 0, 0, out, DI_COMMAND_BUFFER_SIZE);
		}

		case IOCTL_DI_READDISKID:
		{
			if (out == NULL || ioctl->IoLength < DI_COMMAND_BUFFER_SIZE)
				return DI_RESULT_INVALID;
			return DiExecuteDmaRead(state, DI_CMD_READ_DISKID, 0, DI_COMMAND_BUFFER_SIZE, out, DI_COMMAND_BUFFER_SIZE);
		}

		case IOCTL_DI_READ:
		{
			if (!state->PartitionOpen)
				return DI_RESULT_SECURITY;

			u32 length = in[1];
			u32 offsetWords = in[2];
			if (out == NULL || ioctl->IoLength < length || length == 0 || (length & 0x1FU) != 0)
				return DI_RESULT_INVALID;

			u64 byteOffset = state->DataOffset + ((u64)offsetWords << 2);
			if (state->DataSize != 0 && (byteOffset - state->DataOffset) + length > state->DataSize)
				return DI_RESULT_INVALID;

			return DiExecuteDmaRead(state, DI_CMD_READ, (u32)(byteOffset >> 2), length, out, length);
		}

		case IOCTL_DI_UNENCRYPTEDREAD:
		{
			u32 length = in[1];
			u32 offsetWords = in[2];
			if (out == NULL || ioctl->IoLength < length || length == 0 || (length & 0x1FU) != 0)
				return DI_RESULT_INVALID;

			u64 byteOffset = ((u64)offsetWords) << 2;
			if (!IsUnencryptedRangeAllowed(byteOffset, length))
				return DI_RESULT_SECURITY;

			return DiExecuteDmaRead(state, DI_CMD_READ, offsetWords, length, out, length);
		}

		case IOCTL_DI_WAITFORCOVERCLOSE:
		{
			if ((DiReadCoverRegister() & DICVR_CVR) == 0)
				return DI_RESULT_COVER_CLOSED;

			if (state->CoverCloseWaitMsg != NULL)
				return IPC_EEXIST;

			state->CoverCloseWaitMsg = message;
			OSRegisterEventHandler(IRQ_DI, state->QueueId, DI_MSG_IRQ);
			DiUnmaskCoverInterrupt();
			OSClearAndEnableDIInterrupt();
			*isAsync = true;
			return IPC_SUCCESS;
		}

		case IOCTL_DI_GETCOVERREG:
		{
			if (out == NULL || ioctl->IoLength < sizeof(u32))
				return DI_RESULT_INVALID;
			out[0] = DiReadCoverRegister();
			OSDCFlushRange(out, sizeof(u32));
			return DI_RESULT_OK;
		}

		case IOCTL_DI_NOTIFYRESET:
		{
			state->LastError = 0;
			DiClearCoverInterrupt();
			return DI_RESULT_OK;
		}

		case IOCTL_DI_SETSPINUPFLAG:
		{
			state->SpinupEnabled = (in[1] != 0);
			OSSetDiSpinup(state->SpinupEnabled);
			return DI_RESULT_OK;
		}

		case IOCTL_DI_CLEARCOVERINT:
		{
			DiClearCoverInterrupt();
			return DI_RESULT_OK;
		}

		case IOCTL_DI_GETCOVERSTATUS:
		{
			if (out == NULL || ioctl->IoLength < sizeof(u32))
				return DI_RESULT_INVALID;
			out[0] = (DiReadCoverRegister() & DICVR_CVR) ? DI_COVER_STATUS_OPEN : DI_COVER_STATUS_CLOSED;
			OSDCFlushRange(out, sizeof(u32));
			return DI_RESULT_OK;
		}

		case IOCTL_DI_UNMASKCOVERINT:
		{
			DiUnmaskCoverInterrupt();
			return DI_RESULT_OK;
		}

		case IOCTL_DI_RESET:
		{
			bool spinup = (in[1] != 0);
			DiResetDrive(state, spinup);
			return DI_RESULT_OK;
		}

		case IOCTL_DI_CLOSEPARTITION:
		{
			if (state->TitleKeyHandle != 0)
			{
				OSIOSCDeleteObject(state->TitleKeyHandle);
				state->TitleKeyHandle = 0;
			}
			state->PartitionOpen = false;
			state->PartitionEncrypted = false;
			state->PartitionOffset = 0;
			state->DataOffset = 0;
			state->DataSize = 0;
			return DI_RESULT_OK;
		}

		case IOCTL_DI_ENABLEDVDVIDEO:
		{
			// in[1] != 0 enables DVD video (clears DIFLAGS_NO_DVD), 0 disables it
			bool disableDvd = (in[1] == 0);
			OSSetDvdReadDisable(disableDvd);
			return IPC_SUCCESS;
		}

		case IOCTL_DI_GETSTATUSREG:
		{
			if (out == NULL || ioctl->IoLength < sizeof(u32))
				return DI_RESULT_INVALID;
			out[0] = DiReadStatusRegister();
			OSDCFlushRange(out, sizeof(u32));
			return DI_RESULT_OK;
		}

		case IOCTL_DI_REQUESTERROR:
		{
			if (out == NULL || ioctl->IoLength < sizeof(u32))
				return DI_RESULT_INVALID;
			u32 err = 0;
			s32 res = DiExecuteImmediate(state, DI_CMD_REQ_ERROR, 0, 0, &err);
			if (res == DI_RESULT_OK)
			{
				state->LastError = err;
				out[0] = err;
				OSDCFlushRange(out, sizeof(u32));
			}
			return res;
		}

		case IOCTL_DI_STOPMOTOR:
		{
			u32 flags = ((in[1] & 1U) << 17) | ((in[2] & 1U) << 20);
			return DiExecuteImmediate(state, DI_CMD_STOP_MOTOR | flags, 0, 0, NULL);
		}

		case IOCTL_DI_AUDIOBUFFERCONFIG:
		{
			u32 enable = (in[1] != 0) ? (1U << 16) : 0U;
			u32 size = in[2] & 0x0FU;
			return DiExecuteImmediate(state, DI_CMD_AUDIO_CFG | enable | size, 0, 0, NULL);
		}

		default:
			return DI_RESULT_INVALID;
	}
}

static s32 HandleIoctlv(DiState* state, IpcMessage* message)
{
	const IoctlvMessage* ioctlv = &message->Request.Message.Ioctlv;

	if (message->Request.FileDescriptor != DI_FD_HANDLE)
		return IPC_EINVAL;

	if (ioctlv->Ioctl != IOCTL_DI_OPENPARTITION)
		return DI_RESULT_INVALID;

	// DVDLowOpenPartition: 3 input vectors (cmd, ticket, certs), 2 output vectors (tmd, error)
	if (ioctlv->InputArgc != 3 || ioctlv->IoArgc != 2)
		return DI_RESULT_INVALID;

	const IoctlvMessageData* vec = ioctlv->MessageData;
	if (vec[0].Data == NULL || vec[0].Length < DI_COMMAND_BUFFER_SIZE)
		return DI_RESULT_INVALID;

	const u32* cmd = (const u32*)vec[0].Data;
	u64 partOffset = ((u64)cmd[1]) << 2;

	// Read partition header (0x20 bytes at partition offset + 0x2A4 = data offset & size)
	u32 partHdr[8] ALIGNED(32);
	memset(partHdr, 0, sizeof(partHdr));
	s32 res = DiExecuteDmaRead(state, DI_CMD_READ, (u32)((partOffset + 0x2A0ULL) >> 2), sizeof(partHdr), partHdr,
	                           sizeof(partHdr));
	if (res != DI_RESULT_OK)
		return res;

	// Partition header words at +0x2B4/+0x2B8 (indices 5 and 6 relative to +0x2A0): data offset & data size (in words)
	u64 dataOff = ((u64)partHdr[5]) << 2;
	u64 dataSz = ((u64)partHdr[6]) << 2;

	state->PartitionOpen = true;
	state->PartitionEncrypted = false;
	state->PartitionOffset = partOffset;
	state->DataOffset = partOffset + dataOff;
	state->DataSize = dataSz;

	if (vec[4].Data != NULL && vec[4].Length >= sizeof(u32))
	{
		*(u32*)vec[4].Data = 0;
		OSDCFlushRange(vec[4].Data, sizeof(u32));
	}

	return DI_RESULT_OK;
}

s32 DiInit(DiState* state, void** queueBuf, u32 queueLen, void** irqQueueBuf, u32 irqQueueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	state->IrqQueueId = -1;

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSCreateMessageQueue(irqQueueBuf, irqQueueLen);
	if (ret < 0)
		return ret;
	state->IrqQueueId = ret;

	DiHardwareInit(state);

	if (OSRegisterEventHandler(IRQ_DI, state->IrqQueueId, DI_MSG_IRQ) == IPC_SUCCESS)
		OSClearAndEnableDIInterrupt();

	ret = OSRegisterResourceManager(DI_DEVICE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void DiProcessMessage(DiState* state, void* rawMessage)
{
	if (rawMessage == DI_MSG_IRQ)
	{
		if (state->CoverCloseWaitMsg != NULL && (DiReadCoverRegister() & DICVR_CVR) == 0)
		{
			DiClearCoverInterrupt();
			IpcMessage* waitMsg = state->CoverCloseWaitMsg;
			state->CoverCloseWaitMsg = NULL;
			OSRegisterEventHandler(IRQ_DI, state->IrqQueueId, DI_MSG_IRQ);
			OSResourceReply(waitMsg, DI_RESULT_COVER_CLOSED);
		}
		OSClearAndEnableDIInterrupt();
		return;
	}

	IpcMessage* message = (IpcMessage*)rawMessage;
	bool isAsync = false;
	s32 result = DI_RESULT_INVALID;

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
		case IOS_IOCTLV:
			result = HandleIoctlv(state, message);
			break;
		default:
			result = DI_RESULT_INVALID;
			break;
	}

	if (!isAsync || result < 0)
		OSResourceReply(message, result);
}

#ifndef DI_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: DI: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = DiInit(&_diState, _diQueueBuffer, sizeof(_diQueueBuffer) / sizeof(_diQueueBuffer[0]),
	                 _diIrqQueueBuffer, sizeof(_diIrqQueueBuffer) / sizeof(_diIrqQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		void* rawMessage = NULL;
		ret = OSReceiveMessage(_diState.QueueId, &rawMessage, 0);
		if (ret < 0)
			continue;

		DiProcessMessage(&_diState, rawMessage);
	}

	return 0;
}
#endif
