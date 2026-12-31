/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	wd - Wireless Driver Management (/dev/net/wd/command) resource manager

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/printk.h>
#include <ios/syscalls.h>
#include <ios/wl.h>
#include <string.h>

#include "wd.h"

#ifndef WD_TEST_BUILD
static WdState _wdState;
static void* _wdQueueBuffer[16] ALIGNED(16);
#endif

static s32 QueryWlInfo(WdInfo* info)
{
	memset(info, 0, sizeof(*info));
	info->EnabledChannels = 0x1FFFU; // Channels 1..13
	info->CountryCode[0] = 'U';
	info->CountryCode[1] = 'S';

	s32 wlFd = OSOpenFD(WL_DEVICE_PATH, 0);
	if (wlFd < 0)
		return wlFd;

	u8 mac[8] ALIGNED(32);
	memset(mac, 0, sizeof(mac));
	if (OSIoctlFD(wlFd, IOCTL_WL_GET_MAC, NULL, 0, mac, 6U) == IPC_SUCCESS)
		memcpy(info->MacAddress, mac, 6U);

	WlStatus st ALIGNED(32);
	memset(&st, 0, sizeof(st));
	if (OSIoctlFD(wlFd, IOCTL_WL_GET_STATUS, NULL, 0, &st, sizeof(st)) == IPC_SUCCESS)
	{
		info->ChipId = st.ChipId;
		info->LinkState = (u16)st.LinkUp;
	}

	OSCloseFD(wlFd);
	return IPC_SUCCESS;
}

static s32 HandleOpen(WdState* state, const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, WD_DEVICE_PATH) != 0)
		return IPC_ENOENT;

	state->Mode = (request->Message.Open.Mode != 0) ? (u32)request->Message.Open.Mode : WD_MODE_INFRASTRUCTURE;
	return WD_FD_HANDLE;
}

static s32 HandleClose(const IpcRequest* request)
{
	if (request->FileDescriptor != WD_FD_HANDLE)
		return IPC_EINVAL;
	return IPC_SUCCESS;
}

static s32 HandleIoctlv(WdState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != WD_FD_HANDLE)
		return IPC_EINVAL;

	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	const IoctlvMessageData* vec = ioctlv->MessageData;

	switch (ioctlv->Ioctl)
	{
		case IOCTLV_WD_GET_MODE:
			return (s32)state->Mode;

		case IOCTLV_WD_SET_LINKSTATE:
		{
			if (ioctlv->InputArgc < 1 || vec[0].Data == NULL || vec[0].Length < sizeof(u32))
				return IPC_EINVAL;
			state->LinkState = *(const u32*)vec[0].Data;
			return IPC_SUCCESS;
		}

		case IOCTLV_WD_GET_LINKSTATE:
		{
			WlStatus st ALIGNED(32);
			s32 wlFd = OSOpenFD(WL_DEVICE_PATH, 0);
			if (wlFd >= 0)
			{
				if (OSIoctlFD(wlFd, IOCTL_WL_GET_STATUS, NULL, 0, &st, sizeof(st)) == IPC_SUCCESS)
					state->LinkState = st.LinkUp;
				OSCloseFD(wlFd);
			}
			return (s32)state->LinkState;
		}

		case IOCTLV_WD_GET_INFO:
		{
			if (ioctlv->IoArgc < 1 || vec[0].Data == NULL || vec[0].Length < sizeof(WdInfo))
				return IPC_EINVAL;
			WdInfo info;
			QueryWlInfo(&info);
			info.Mode = (u16)state->Mode;
			if (state->LinkState != 0)
				info.LinkState = (u16)state->LinkState;
			memcpy(vec[0].Data, &info, sizeof(info));
			OSDCFlushRange(vec[0].Data, sizeof(info));
			return IPC_SUCCESS;
		}

		case IOCTLV_WD_GET_VERSION:
		{
			if (ioctlv->IoArgc >= 1 && vec[0].Data != NULL && vec[0].Length >= sizeof(u32))
			{
				*(u32*)vec[0].Data = WD_VERSION;
				OSDCFlushRange(vec[0].Data, sizeof(u32));
			}
			return IPC_SUCCESS;
		}

		case IOCTLV_WD_SCAN:
		{
			if (ioctlv->IoArgc < 1 || vec[ioctlv->InputArgc].Data == NULL)
				return IPC_EINVAL;

			const IoctlvMessageData* outVec = &vec[ioctlv->InputArgc];
			u32 maxCount = outVec->Length / sizeof(WdBssInfo);
			u32 copyCount = state->BssCount < maxCount ? state->BssCount : maxCount;
			if (copyCount > 0)
			{
				memcpy(outVec->Data, state->BssList, copyCount * sizeof(WdBssInfo));
				OSDCFlushRange(outVec->Data, copyCount * sizeof(WdBssInfo));
			}
			return (s32)copyCount;
		}

		case IOCTLV_WD_ASSOC:
		{
			if (ioctlv->InputArgc < 1 || vec[0].Data == NULL || vec[0].Length < sizeof(WlAssocRequest))
				return IPC_EINVAL;
			s32 wlFd = OSOpenFD(WL_DEVICE_PATH, 0);
			if (wlFd < 0)
				return wlFd;
			s32 ret = OSIoctlFD(wlFd, IOCTL_WL_ASSOC, vec[0].Data, sizeof(WlAssocRequest), NULL, 0);
			OSCloseFD(wlFd);
			if (ret == IPC_SUCCESS)
				state->LinkState = 1U;
			return ret;
		}

		case IOCTLV_WD_DISASSOC:
		{
			s32 wlFd = OSOpenFD(WL_DEVICE_PATH, 0);
			if (wlFd >= 0)
			{
				OSIoctlFD(wlFd, IOCTL_WL_DISASSOC, NULL, 0, NULL, 0);
				OSCloseFD(wlFd);
			}
			state->LinkState = 0U;
			return IPC_SUCCESS;
		}

		case IOCTLV_WD_MP_SEND_FRAME:
		{
			if (ioctlv->InputArgc < 1 || vec[0].Data == NULL || vec[0].Length == 0)
				return IPC_EINVAL;
			s32 wlFd = OSOpenFD(WL_DEVICE_PATH, 0);
			if (wlFd < 0)
				return wlFd;
			IoctlvMessageData wlVec[1] = { { vec[0].Data, vec[0].Length } };
			s32 ret = OSIoctlvFD(wlFd, IOCTLV_WL_SEND_FRAME, 1, 0, wlVec);
			OSCloseFD(wlFd);
			return ret;
		}

		default:
			return IPC_EINVAL;
	}
}

s32 WdInit(WdState* state, void** queueBuf, u32 queueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	state->Mode = WD_MODE_INFRASTRUCTURE;

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSRegisterResourceManager(WD_DEVICE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void WdProcessMessage(WdState* state, IpcMessage* message)
{
	s32 result = IPC_EINVAL;
	switch (message->Request.Command)
	{
		case IOS_OPEN:
			result = HandleOpen(state, &message->Request);
			break;
		case IOS_CLOSE:
			result = HandleClose(&message->Request);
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

#ifndef WD_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: WD: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = WdInit(&_wdState, _wdQueueBuffer, sizeof(_wdQueueBuffer) / sizeof(_wdQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		IpcMessage* message = NULL;
		ret = OSReceiveMessage(_wdState.QueueId, &message, 0);
		if (ret < 0 || message == NULL)
			continue;

		WdProcessMessage(&_wdState, message);
	}

	return 0;
}
#endif
