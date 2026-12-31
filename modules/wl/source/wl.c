/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	wl - Broadcom BCM4318 SDIO1 Wi-Fi Driver (/dev/wl0) resource manager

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

#include "wl.h"

#ifndef WL_TEST_BUILD
static WlState _wlState;
static void* _wlQueueBuffer[16] ALIGNED(16);
static void* _wlIrqQueueBuffer[8] ALIGNED(16);
#endif

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, WL_DEVICE_PATH) == 0)
		return WL_FD_HANDLE;

	return IPC_ENOENT;
}

static s32 HandleClose(const IpcRequest* request)
{
	if (request->FileDescriptor != WL_FD_HANDLE)
		return IPC_EINVAL;
	return IPC_SUCCESS;
}

static s32 HandleIoctl(WlState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != WL_FD_HANDLE)
		return IPC_EINVAL;

	const IoctlMessage* ioctl = &request->Message.Ioctl;
	switch (ioctl->Ioctl)
	{
		case IOCTL_WL_INIT:
		{
			s32 ret = state->Initialized ? IPC_SUCCESS : WlHardwareInit(state);
			if (ret == IPC_SUCCESS && ioctl->IoBuffer != NULL && ioctl->IoLength >= sizeof(u32))
			{
				*(u32*)ioctl->IoBuffer = state->ChipId;
				OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			}
			return ret;
		}

		case IOCTL_WL_READ_REG:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(WlRegRequest) || ioctl->IoBuffer == NULL ||
			    ioctl->IoLength < sizeof(u32))
				return IPC_EINVAL;
			const WlRegRequest* req = (const WlRegRequest*)ioctl->InputBuffer;
			u8 val = 0;
			s32 ret = WlSdioReadByte(state, (u8)req->Function, req->Address, &val);
			if (ret == IPC_SUCCESS)
			{
				*(u32*)ioctl->IoBuffer = val;
				OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			}
			return ret;
		}

		case IOCTL_WL_WRITE_REG:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(WlRegRequest))
				return IPC_EINVAL;
			const WlRegRequest* req = (const WlRegRequest*)ioctl->InputBuffer;
			return WlSdioWriteByte(state, (u8)req->Function, req->Address, (u8)req->Value);
		}

		case IOCTL_WL_GET_MAC:
		{
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < 6U)
				return IPC_EINVAL;
			memcpy(ioctl->IoBuffer, state->MacAddr, 6U);
			OSDCFlushRange(ioctl->IoBuffer, 6U);
			return IPC_SUCCESS;
		}

		case IOCTL_WL_GET_STATUS:
		{
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(WlStatus))
				return IPC_EINVAL;
			WlStatus st;
			st.Initialized = state->Initialized ? 1U : 0U;
			st.ChipId = state->ChipId;
			st.Rca = state->Rca;
			st.LinkUp = state->LinkUp ? 1U : 0U;
			st.Channel = state->Channel;
			st.Rssi = state->Rssi;
			st.TxFrames = state->TxFrames;
			st.RxFrames = state->RxFrames;
			memcpy(ioctl->IoBuffer, &st, sizeof(st));
			OSDCFlushRange(ioctl->IoBuffer, sizeof(st));
			return IPC_SUCCESS;
		}

		case IOCTL_WL_SET_CHANNEL:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(u32))
				return IPC_EINVAL;
			u32 ch = *(const u32*)ioctl->InputBuffer;
			if (ch < 1U || ch > 14U)
				return IPC_EINVAL;
			state->Channel = ch;
			return IPC_SUCCESS;
		}

		case IOCTL_WL_ASSOC:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(WlAssocRequest))
				return IPC_EINVAL;
			const WlAssocRequest* req = (const WlAssocRequest*)ioctl->InputBuffer;
			if (req->SsidLength > WL_MAX_SSID_LEN)
				return IPC_EINVAL;
			memcpy(state->AssocBssid, req->Bssid, 6U);
			memset(state->AssocSsid, 0, sizeof(state->AssocSsid));
			memcpy(state->AssocSsid, req->Ssid, req->SsidLength);
			if (req->Channel >= 1U && req->Channel <= 14U)
				state->Channel = req->Channel;
			state->LinkUp = true;
			state->Rssi = -48;
			return IPC_SUCCESS;
		}

		case IOCTL_WL_DISASSOC:
		{
			state->LinkUp = false;
			state->Rssi = 0;
			memset(state->AssocBssid, 0, sizeof(state->AssocBssid));
			memset(state->AssocSsid, 0, sizeof(state->AssocSsid));
			return IPC_SUCCESS;
		}

		default:
			return IPC_EINVAL;
	}
}

static s32 HandleIoctlv(WlState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != WL_FD_HANDLE)
		return IPC_EINVAL;

	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	const IoctlvMessageData* vec = ioctlv->MessageData;

	switch (ioctlv->Ioctl)
	{
		case IOCTLV_WL_SEND_FRAME:
		{
			if (ioctlv->InputArgc < 1 || vec[0].Data == NULL || vec[0].Length == 0)
				return IPC_EINVAL;
			s32 ret = WlSdioTransferExtended(state, 2, BCM_FN2_FIFO_ADDR, true, vec[0].Data, vec[0].Length);
			if (ret == IPC_SUCCESS)
			{
				state->TxFrames++;
				return (s32)vec[0].Length;
			}
			return ret;
		}

		case IOCTLV_WL_RECV_FRAME:
		{
			if (ioctlv->IoArgc < 1 || vec[0].Data == NULL || vec[0].Length == 0)
				return IPC_EINVAL;
			s32 ret = WlSdioTransferExtended(state, 2, BCM_FN2_FIFO_ADDR, false, vec[0].Data, vec[0].Length);
			if (ret == IPC_SUCCESS)
			{
				state->RxFrames++;
				return (s32)vec[0].Length;
			}
			return ret;
		}

		default:
			return IPC_EINVAL;
	}
}

s32 WlInit(WlState* state, void** queueBuf, u32 queueLen, void** irqQueueBuf, u32 irqQueueLen)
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

	OSRegisterEventHandler(IRQ_WIFI, state->IrqQueueId, WL_MSG_IRQ);

	// Register /dev/wl0 before probing BCM4318 hardware so IPC never blocks if SDIO1 is slow
	ret = OSRegisterResourceManager(WL_DEVICE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

#ifdef WL_TEST_BUILD
	WlHardwareInit(state);
#endif

	return IPC_SUCCESS;
}

void WlProcessMessage(WlState* state, IpcMessage* message)
{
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

#ifndef WL_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: WL: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = WlInit(&_wlState, _wlQueueBuffer, sizeof(_wlQueueBuffer) / sizeof(_wlQueueBuffer[0]), _wlIrqQueueBuffer,
	                 sizeof(_wlIrqQueueBuffer) / sizeof(_wlIrqQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		IpcMessage* message = NULL;
		ret = OSReceiveMessage(_wlState.QueueId, &message, 0);
		if (ret < 0 || message == NULL)
			continue;

		WlProcessMessage(&_wlState, message);
	}

	return 0;
}
#endif
