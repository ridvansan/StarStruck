/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ncd - Network Configuration Device (/dev/net/ncd/manage) resource manager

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

#include "ncd.h"

#ifndef NCD_TEST_BUILD
static NcdState _ncdState;
static void* _ncdQueueBuffer[16] ALIGNED(16);
#endif

// Standard FS open modes (matches core/include/fs/fs.h)
#define NCD_FS_MODE_READ  1
#define NCD_FS_MODE_WRITE 2

static void WriteStatus(void* buf, u32 len, s32 status)
{
	if (buf == NULL || len < sizeof(s32))
		return;
	memset(buf, 0, len < NCD_STATUS_BUFFER_SIZE ? len : NCD_STATUS_BUFFER_SIZE);
	*(s32*)buf = status;
	OSDCFlushRange(buf, len);
}

static void DeriveDefaultMac(u8 mac[NCD_MAC_ADDRESS_SIZE])
{
	// Nintendo OUI (00:17:AB) + lower 24 bits of console NG_ID
	u32 ngId = 0x00123456U;
	OSGetIOSCData(KEYRING_CONST_NG_ID, &ngId);
	mac[0] = 0x00;
	mac[1] = 0x17;
	mac[2] = 0xAB;
	mac[3] = (u8)((ngId >> 16) & 0xFF);
	mac[4] = (u8)((ngId >> 8) & 0xFF);
	mac[5] = (u8)(ngId & 0xFF);
}

static s32 LoadConfigFromNand(NcdState* state)
{
	s32 fd = OSOpenFD(NCD_CONFIG_FILE_PATH, NCD_FS_MODE_READ);
	if (fd < 0)
		return NCD_ERR_FS;

	s32 readLen = OSReadFD(fd, state->ConfigData, NCD_CONFIG_SIZE);
	OSCloseFD(fd);
	if (readLen != (s32)NCD_CONFIG_SIZE)
		return NCD_ERR_FS;

	state->ConfigLoaded = true;
	return NCD_SUCCESS;
}

static s32 SaveConfigToNand(NcdState* state)
{
	s32 fd = OSOpenFD(NCD_CONFIG_FILE_PATH, NCD_FS_MODE_WRITE);
	if (fd < 0)
		return NCD_ERR_FS;

	s32 written = OSWriteFD(fd, state->ConfigData, NCD_CONFIG_SIZE);
	OSCloseFD(fd);
	if (written != (s32)NCD_CONFIG_SIZE)
		return NCD_ERR_FS;

	state->ConfigLoaded = true;
	return NCD_SUCCESS;
}

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, NCD_DEVICE_PATH) == 0)
		return NCD_FD_HANDLE;

	return IPC_ENOENT;
}

static s32 HandleClose(const IpcRequest* request)
{
	if (request->FileDescriptor != NCD_FD_HANDLE)
		return IPC_EINVAL;
	return IPC_SUCCESS;
}

static s32 HandleReadConfigLike(NcdState* state, const IoctlvMessage* ioctlv)
{
	if (ioctlv->InputArgc != 0 || (ioctlv->IoArgc != 1 && ioctlv->IoArgc != 2))
		return IPC_EINVAL;

	const IoctlvMessageData* vec = ioctlv->MessageData;
	if (!state->ConfigLoaded)
		LoadConfigFromNand(state);

	if (ioctlv->IoArgc == 1)
	{
		if (vec[0].Data == NULL || vec[0].Length < NCD_CONFIG_SIZE)
			return IPC_EINVAL;
		memcpy(vec[0].Data, state->ConfigData, NCD_CONFIG_SIZE);
		OSDCFlushRange(vec[0].Data, NCD_CONFIG_SIZE);
		return IPC_SUCCESS;
	}

	// 2 output vectors: support both [config(0x1B5C), status(0x20)] and [status(0x20), config(0x1B5C)]
	u32 cfgIdx = (vec[0].Length >= NCD_CONFIG_SIZE) ? 0U : 1U;
	u32 stIdx = 1U - cfgIdx;

	if (vec[cfgIdx].Data == NULL || vec[cfgIdx].Length < NCD_CONFIG_SIZE || vec[stIdx].Data == NULL ||
	    vec[stIdx].Length < sizeof(s32))
		return IPC_EINVAL;

	memcpy(vec[cfgIdx].Data, state->ConfigData, NCD_CONFIG_SIZE);
	OSDCFlushRange(vec[cfgIdx].Data, NCD_CONFIG_SIZE);
	WriteStatus(vec[stIdx].Data, vec[stIdx].Length, NCD_SUCCESS);
	return IPC_SUCCESS;
}

static s32 HandleWriteConfigLike(NcdState* state, const IoctlvMessage* ioctlv, bool persistToNand)
{
	if (ioctlv->InputArgc != 1 || ioctlv->IoArgc != 1)
		return IPC_EINVAL;

	const IoctlvMessageData* vec = ioctlv->MessageData;
	if (vec[0].Data == NULL || vec[0].Length < NCD_CONFIG_SIZE || vec[1].Data == NULL || vec[1].Length < sizeof(s32))
		return IPC_EINVAL;

	memcpy(state->ConfigData, vec[0].Data, NCD_CONFIG_SIZE);
	state->ConfigLoaded = true;

	s32 status = persistToNand ? SaveConfigToNand(state) : NCD_SUCCESS;
	WriteStatus(vec[1].Data, vec[1].Length, status);
	return IPC_SUCCESS;
}

static s32 HandleIoctlv(NcdState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != NCD_FD_HANDLE)
		return IPC_EINVAL;

	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	const IoctlvMessageData* vec = ioctlv->MessageData;

	switch (ioctlv->Ioctl)
	{
		case IOCTLV_NCD_LOCKWIRELESS:
		{
			if (ioctlv->InputArgc != 0 || ioctlv->IoArgc != 1 || vec[0].Data == NULL || vec[0].Length < sizeof(s32))
				return IPC_EINVAL;

			if (state->WirelessLocked)
			{
				WriteStatus(vec[0].Data, vec[0].Length, NCD_ERR_LOCKED);
				return IPC_SUCCESS;
			}

			state->WirelessLocked = true;
			state->WirelessLockId = ++state->NextLockId;
			WriteStatus(vec[0].Data, vec[0].Length, (s32)state->WirelessLockId);
			return IPC_SUCCESS;
		}

		case IOCTLV_NCD_UNLOCKWIRELESS:
		{
			if (ioctlv->InputArgc != 1 || ioctlv->IoArgc != 1 || vec[0].Data == NULL || vec[0].Length < sizeof(u32) ||
			    vec[1].Data == NULL || vec[1].Length < sizeof(s32))
				return IPC_EINVAL;

			u32 lockId = *(const u32*)vec[0].Data;
			if (!state->WirelessLocked || lockId != state->WirelessLockId)
			{
				WriteStatus(vec[1].Data, vec[1].Length, NCD_ERR_INVALID);
				return IPC_SUCCESS;
			}

			state->WirelessLocked = false;
			state->WirelessLockId = 0;
			WriteStatus(vec[1].Data, vec[1].Length, NCD_SUCCESS);
			return IPC_SUCCESS;
		}

		case IOCTLV_NCD_GETIFCONFIG:
		case IOCTLV_NCD_READCONFIG:
			return HandleReadConfigLike(state, ioctlv);

		case IOCTLV_NCD_SETIPCONFIG:
			return HandleWriteConfigLike(state, ioctlv, false);

		case IOCTLV_NCD_WRITECONFIG:
			return HandleWriteConfigLike(state, ioctlv, true);

		case IOCTLV_NCD_GETLINKSTATUS:
		{
			if (ioctlv->InputArgc != 0 || ioctlv->IoArgc != 1 || vec[0].Data == NULL || vec[0].Length < sizeof(u32))
				return IPC_EINVAL;

			WriteStatus(vec[0].Data, vec[0].Length, (s32)state->LinkStatus);
			return IPC_SUCCESS;
		}

		case IOCTLV_NCD_GETWIRELESSMAC:
		{
			if (ioctlv->InputArgc != 0 || ioctlv->IoArgc != 2 || vec[0].Data == NULL || vec[0].Length < sizeof(s32) ||
			    vec[1].Data == NULL || vec[1].Length < NCD_MAC_ADDRESS_SIZE)
				return IPC_EINVAL;

			WriteStatus(vec[0].Data, vec[0].Length, NCD_SUCCESS);
			memcpy(vec[1].Data, state->WirelessMac, NCD_MAC_ADDRESS_SIZE);
			OSDCFlushRange(vec[1].Data, NCD_MAC_ADDRESS_SIZE);
			return IPC_SUCCESS;
		}

		default:
			return IPC_EINVAL;
	}
}

s32 NcdInit(NcdState* state, void** queueBuf, u32 queueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	state->LinkStatus = NCD_LINK_NONE;
	DeriveDefaultMac(state->WirelessMac);

	// Best-effort preload from NAND (succeeds once /shared2/sys/net/02/config.dat exists)
	LoadConfigFromNand(state);

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSRegisterResourceManager(NCD_DEVICE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void NcdProcessMessage(NcdState* state, IpcMessage* message)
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
		case IOS_IOCTLV:
			result = HandleIoctlv(state, &message->Request);
			break;
		default:
			result = IPC_EINVAL;
			break;
	}
	OSResourceReply(message, result);
}

#ifndef NCD_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: NCD: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = NcdInit(&_ncdState, _ncdQueueBuffer, sizeof(_ncdQueueBuffer) / sizeof(_ncdQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		IpcMessage* message = NULL;
		ret = OSReceiveMessage(_ncdState.QueueId, &message, 0);
		if (ret < 0 || message == NULL)
			continue;

		NcdProcessMessage(&_ncdState, message);
	}

	return 0;
}
#endif
