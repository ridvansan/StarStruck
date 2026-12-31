/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	sdi - SD Host Controller Interface (/dev/sdio/slot0) resource manager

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

#include "sdi.h"

#ifndef SDI_TEST_BUILD
static SdiState _sdiState;
static void* _sdiQueueBuffer[16] ALIGNED(16);
static void* _sdiIrqQueueBuffer[8] ALIGNED(16);
#endif

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, SDI_SLOT0_PATH) == 0)
		return SDI_FD_SLOT0;

	return IPC_ENOENT;
}

static s32 HandleClose(const IpcRequest* request)
{
	return (request->FileDescriptor == SDI_FD_SLOT0) ? IPC_SUCCESS : IPC_EINVAL;
}

static s32 HandleIoctl(SdiState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != SDI_FD_SLOT0)
		return IPC_EINVAL;

	const IoctlMessage* ioctl = &request->Message.Ioctl;

	switch (ioctl->Ioctl)
	{
		case IOCTL_SDI_WRITEHCR:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(SdiHcrRequest))
				return IPC_EINVAL;

			const SdiHcrRequest* req = (const SdiHcrRequest*)ioctl->InputBuffer;
			if (req->Register >= 0x100U)
				return IPC_EINVAL;

			if (req->Width == 1)
				SdiWrite8(req->Register, (u8)req->Value);
			else if (req->Width == 2)
				SdiWrite16(req->Register, (u16)req->Value);
			else if (req->Width == 4)
				SdiWrite32(req->Register, req->Value);
			else
				return IPC_EINVAL;

			return IPC_SUCCESS;
		}

		case IOCTL_SDI_READHCR:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(SdiHcrRequest) ||
			    ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(u32))
				return IPC_EINVAL;

			const SdiHcrRequest* req = (const SdiHcrRequest*)ioctl->InputBuffer;
			if (req->Register >= 0x100U)
				return IPC_EINVAL;

			u32 val = 0;
			if (req->Width == 1)
				val = SdiRead8(req->Register);
			else if (req->Width == 2)
				val = SdiRead16(req->Register);
			else if (req->Width == 4)
				val = SdiRead32(req->Register);
			else
				return IPC_EINVAL;

			*(u32*)ioctl->IoBuffer = val;
			OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			return IPC_SUCCESS;
		}

		case IOCTL_SDI_RESETCARD:
		{
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(u32))
				return IPC_EINVAL;

			u32 rca = 0;
			s32 ret = SdiResetCard(state, &rca);
			*(u32*)ioctl->IoBuffer = rca;
			OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			return ret;
		}

		case IOCTL_SDI_SETCLK:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(u32))
				return IPC_EINVAL;

			return SdiSetClock(*(const u32*)ioctl->InputBuffer);
		}

		case IOCTL_SDI_SENDCMD:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(SdiCommandRequest))
				return IPC_EINVAL;

			u32 resp[4] = { 0, 0, 0, 0 };
			s32 ret = SdiSendCommand(state, (const SdiCommandRequest*)ioctl->InputBuffer, NULL, 0, resp);
			if (ret == IPC_SUCCESS && ioctl->IoBuffer != NULL && ioctl->IoLength >= sizeof(resp))
			{
				memcpy(ioctl->IoBuffer, resp, sizeof(resp));
				OSDCFlushRange(ioctl->IoBuffer, sizeof(resp));
			}
			return ret;
		}

		case IOCTL_SDI_SETBUSWIDTH:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(u32))
				return IPC_EINVAL;

			u32 width = *(const u32*)ioctl->InputBuffer;
			u8 hctl = SdiRead8(SDHC_REG_HOST_CTL);
			if (width == 4)
				hctl |= SDHC_HCTL_4BIT_MODE;
			else if (width == 1)
				hctl &= (u8)~SDHC_HCTL_4BIT_MODE;
			else
				return IPC_EINVAL;

			SdiWrite8(SDHC_REG_HOST_CTL, hctl);
			return IPC_SUCCESS;
		}

		case IOCTL_SDI_GETSTATUS:
		{
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(u32))
				return IPC_EINVAL;

			*(u32*)ioctl->IoBuffer = SdiGetStatus(state);
			OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			return IPC_SUCCESS;
		}

		case IOCTL_SDI_GETOCR:
		{
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(u32))
				return IPC_EINVAL;

			*(u32*)ioctl->IoBuffer = state->CardOcr;
			OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			return IPC_SUCCESS;
		}

		default:
			return IPC_EINVAL;
	}
}

static s32 HandleIoctlv(SdiState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != SDI_FD_SLOT0)
		return IPC_EINVAL;

	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	if (ioctlv->Ioctl != IOCTL_SDI_SENDCMD)
		return IPC_EINVAL;

	// libogc wiisd uses (in=2, io=1): vec[0]=SdiCommandRequest, vec[1]=data buffer, vec[2]=u32 resp[4]
	if (ioctlv->InputArgc != 2 || ioctlv->IoArgc != 1)
		return IPC_EINVAL;

	const IoctlvMessageData* vec = ioctlv->MessageData;
	if (vec[0].Data == NULL || vec[0].Length < sizeof(SdiCommandRequest))
		return IPC_EINVAL;

	u32 resp[4] = { 0, 0, 0, 0 };
	s32 ret = SdiSendCommand(state, (const SdiCommandRequest*)vec[0].Data, vec[1].Data, vec[1].Length, resp);
	if (ret == IPC_SUCCESS && vec[2].Data != NULL && vec[2].Length >= sizeof(resp))
	{
		memcpy(vec[2].Data, resp, sizeof(resp));
		OSDCFlushRange(vec[2].Data, sizeof(resp));
	}

	return ret;
}

s32 SdiInit(SdiState* state, void** queueBuf, u32 queueLen, void** irqQueueBuf, u32 irqQueueLen)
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

	SdiHardwareInit(state);

	if (OSRegisterEventHandler(IRQ_SDHC, state->IrqQueueId, SDI_MSG_IRQ) == IPC_SUCCESS)
		OSClearAndEnableSDInterrupt(0);

	ret = OSRegisterResourceManager(SDI_SLOT0_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void SdiProcessMessage(SdiState* state, void* rawMessage)
{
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
			result = HandleIoctl(state, &message->Request);
			break;
		case IOS_IOCTLV:
			result = HandleIoctlv(state, &message->Request);
			break;
		default:
			result = IPC_EINVAL;
			break;
	}

	OSResourceReply(message, result);
}

#ifndef SDI_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: SDI: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = SdiInit(&_sdiState, _sdiQueueBuffer, sizeof(_sdiQueueBuffer) / sizeof(_sdiQueueBuffer[0]),
	                  _sdiIrqQueueBuffer, sizeof(_sdiIrqQueueBuffer) / sizeof(_sdiIrqQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		void* rawMessage = NULL;
		ret = OSReceiveMessage(_sdiState.QueueId, &rawMessage, 0);
		if (ret < 0)
			continue;

		SdiProcessMessage(&_sdiState, rawMessage);
	}

	return 0;
}
#endif
