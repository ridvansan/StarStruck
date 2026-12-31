/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ehci - USB 2.0 EHCI (/dev/usb/ehc) resource manager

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

#include "ehci.h"

#ifndef EHCI_TEST_BUILD
static EhciState _ehciState;
static void* _ehciQueueBuffer[16] ALIGNED(16);
static void* _ehciIrqQueueBuffer[8] ALIGNED(16);
#endif

static u32 ParseHex(const char* s)
{
	u32 val = 0;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		s += 2;

	while (*s != '\0')
	{
		char c = *s;
		u32 digit;
		if (c >= '0' && c <= '9')
			digit = (u32)(c - '0');
		else if (c >= 'a' && c <= 'f')
			digit = (u32)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			digit = (u32)(c - 'A' + 10);
		else
			break;
		val = (val << 4) | digit;
		s++;
	}
	return val;
}

static EhciDevice* GetDeviceByFd(EhciState* state, s32 fd)
{
	if (fd < 0 || fd >= (s32)EHCI_MAX_DEVICES)
		return NULL;
	if (!state->Devices[fd].Connected)
		return NULL;
	return &state->Devices[fd];
}

static s32 HandleOpen(EhciState* state, const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, EHCI_DEVICE_PATH) == 0)
		return EHCI_ROOT_HUB_FD;

	// Expect "/dev/usb/ehc/<vid>/<pid>"
	const u32 prefixLen = sizeof(EHCI_DEVICE_PATH) - 1U;
	if (strncmp(path, EHCI_DEVICE_PATH, prefixLen) != 0 || path[prefixLen] != '/')
		return IPC_ENOENT;

	const char* vidStr = path + prefixLen + 1;
	const char* slash = vidStr;
	while (*slash != '\0' && *slash != '/')
		slash++;
	if (*slash != '/' || slash[1] == '\0')
		return IPC_EINVAL;

	u16 vid = (u16)ParseHex(vidStr);
	u16 pid = (u16)ParseHex(slash + 1);
	for (u32 i = 0; i < EHCI_MAX_DEVICES; i++)
	{
		if (state->Devices[i].Connected && state->Devices[i].VendorId == vid && state->Devices[i].ProductId == pid)
			return (s32)i;
	}

	return IPC_ENOENT;
}

static s32 HandleClose(EhciState* state, const IpcRequest* request)
{
	s32 fd = request->FileDescriptor;
	if (fd == EHCI_ROOT_HUB_FD)
		return IPC_SUCCESS;

	EhciDevice* dev = GetDeviceByFd(state, fd);
	if (dev == NULL)
		return IPC_EINVAL;

	if (dev->RemovalHook != NULL)
	{
		IpcMessage* hook = dev->RemovalHook;
		dev->RemovalHook = NULL;
		OSResourceReply(hook, IPC_SUCCESS);
	}
	return IPC_SUCCESS;
}

static s32 HandleIoctl(EhciState* state, IpcMessage* message, bool* isAsync)
{
	const IpcRequest* request = &message->Request;
	const IoctlMessage* ioctl = &request->Message.Ioctl;
	s32 fd = request->FileDescriptor;

	if (fd == EHCI_ROOT_HUB_FD)
	{
		if (ioctl->Ioctl == EHCI_IOCTL_GETHUBSTATUS)
		{
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(u32))
				return IPC_EINVAL;
			*(u32*)ioctl->IoBuffer = EhciReadHubParams();
			OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			return IPC_SUCCESS;
		}
		return IPC_EINVAL;
	}

	EhciDevice* dev = GetDeviceByFd(state, fd);
	if (dev == NULL)
		return IPC_EINVAL;

	switch (ioctl->Ioctl)
	{
		case EHCI_IOCTL_SUSPENDDEV:
			dev->Suspended = true;
			return EhciSuspendPort(state, dev->Port);

		case EHCI_IOCTL_RESUMEDEV:
			dev->Suspended = false;
			return EhciResumePort(state, dev->Port);

		case EHCI_IOCTL_DEVREMOVALHOOK:
			if (dev->RemovalHook != NULL)
				return IPC_EEXIST;
			dev->RemovalHook = message;
			*isAsync = true;
			return IPC_SUCCESS;

		default:
			return IPC_EINVAL;
	}
}

static s32 HandleIoctlv(EhciState* state, const IpcRequest* request)
{
	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	const IoctlvMessageData* vec = ioctlv->MessageData;
	s32 fd = request->FileDescriptor;

	if (fd == EHCI_ROOT_HUB_FD)
	{
		switch (ioctlv->Ioctl)
		{
			case EHCI_IOCTL_GETPORTSTATUS:
			{
				if (ioctlv->InputArgc != 1 || ioctlv->IoArgc != 1 || vec[0].Data == NULL || vec[0].Length != 1 ||
				    vec[1].Data == NULL || vec[1].Length < sizeof(u32))
					return IPC_EINVAL;
				u8 port = *(const u8*)vec[0].Data;
				if (port >= state->PortCount)
					return IPC_EINVAL;
				*(u32*)vec[1].Data = EhciReadPortStatus(port);
				OSDCFlushRange(vec[1].Data, sizeof(u32));
				return IPC_SUCCESS;
			}

			case EHCI_IOCTL_SETPORTSTATUS:
			{
				if (ioctlv->InputArgc != 2 || vec[0].Data == NULL || vec[0].Length != 1 || vec[1].Data == NULL ||
				    vec[1].Length < sizeof(u32))
					return IPC_EINVAL;
				u8 port = *(const u8*)vec[0].Data;
				if (port >= state->PortCount)
					return IPC_EINVAL;
				EhciWritePortStatus(port, *(const u32*)vec[1].Data);
				return IPC_SUCCESS;
			}

			case EHCI_IOCTL_GETDEVLIST:
			{
				if (ioctlv->InputArgc != 2 || ioctlv->IoArgc != 2 || vec[0].Data == NULL || vec[0].Length != 1 ||
				    vec[1].Data == NULL || vec[1].Length != 1 || vec[2].Data == NULL || vec[2].Length != 1)
					return IPC_EINVAL;

				u8 maxEntries = *(const u8*)vec[0].Data;
				u8 ifaceClass = *(const u8*)vec[1].Data;
				if (maxEntries != 0 &&
				    (vec[3].Data == NULL || vec[3].Length < (u32)maxEntries * sizeof(EhciDeviceListEntry)))
					return IPC_EINVAL;

				EhciDeviceListEntry* entries = (EhciDeviceListEntry*)vec[3].Data;
				u8 count = 0;
				for (u32 i = 0; i < EHCI_MAX_DEVICES && count < maxEntries; i++)
				{
					const EhciDevice* d = &state->Devices[i];
					if (!d->Connected)
						continue;
					if (ifaceClass != 0 && d->InterfaceClass != ifaceClass)
						continue;
					entries[count].Unknown = 0;
					entries[count].InterfaceClass = d->InterfaceClass;
					entries[count].VendorId = d->VendorId;
					entries[count].ProductId = d->ProductId;
					entries[count].Padding = 0;
					count++;
				}

				*(u8*)vec[2].Data = count;
				OSDCFlushRange(vec[2].Data, 1);
				if (maxEntries != 0)
					OSDCFlushRange(entries, (u32)maxEntries * sizeof(EhciDeviceListEntry));
				return IPC_SUCCESS;
			}

			default:
				return IPC_EINVAL;
		}
	}

	EhciDevice* dev = GetDeviceByFd(state, fd);
	if (dev == NULL)
		return IPC_EINVAL;

	switch (ioctlv->Ioctl)
	{
		case EHCI_IOCTL_CTRLMSG:
		{
			if (ioctlv->InputArgc != 6 || ioctlv->IoArgc != 1)
				return IPC_EINVAL;
			if (vec[0].Data == NULL || vec[1].Data == NULL || vec[2].Data == NULL || vec[3].Data == NULL ||
			    vec[4].Data == NULL)
				return IPC_EINVAL;

			u8 setup[8];
			setup[0] = *(const u8*)vec[0].Data;
			setup[1] = *(const u8*)vec[1].Data;
			memcpy(&setup[2], vec[2].Data, 2); // little-endian wValue
			memcpy(&setup[4], vec[3].Data, 2); // little-endian wIndex
			memcpy(&setup[6], vec[4].Data, 2); // little-endian wLength

			u16 length = (u16)((u16)setup[6] | ((u16)setup[7] << 8));
			if (length > vec[6].Length)
				return IPC_EINVAL;

			return EhciControlTransfer(state, dev, setup, vec[6].Data, length);
		}

		case EHCI_IOCTL_BLKMSG:
		{
			if (ioctlv->InputArgc != 2 || ioctlv->IoArgc != 1 || vec[0].Data == NULL || vec[1].Data == NULL)
				return IPC_EINVAL;
			u8 endpoint = *(const u8*)vec[0].Data;
			u16 length = *(const u16*)vec[1].Data;
			if (length > vec[2].Length)
				return IPC_EINVAL;
			return EhciBulkTransfer(state, dev, endpoint, vec[2].Data, length);
		}

		case EHCI_IOCTL_INTRMSG:
		{
			if (ioctlv->InputArgc != 2 || ioctlv->IoArgc != 1 || vec[0].Data == NULL || vec[1].Data == NULL)
				return IPC_EINVAL;
			u8 endpoint = *(const u8*)vec[0].Data;
			u16 length = *(const u16*)vec[1].Data;
			if (length > vec[2].Length)
				return IPC_EINVAL;
			return EhciInterruptTransfer(state, dev, endpoint, vec[2].Data, length);
		}

		default:
			return IPC_EINVAL;
	}
}

static void HandlePortChanges(EhciState* state)
{
	if (state->PortChange)
		EhciScanPorts(state);

	// Something changed again during the scan, the requests that came in meanwhile go first
	if (state->PortChange)
		OSSendMessage(state->QueueId, EHCI_MSG_IRQ, RegisteredEventHandler);

	EhciWatchPorts(state);
}

s32 EhciInit(EhciState* state, void** queueBuf, u32 queueLen, void** irqQueueBuf, u32 irqQueueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	state->IrqQueueId = -1;
	state->InterruptQueueId = -1;

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSCreateMessageQueue(irqQueueBuf, irqQueueLen);
	if (ret < 0)
		return ret;
	state->IrqQueueId = ret;

	ret = OSCreateMessageQueue(state->TimerQueueBuffer, 1);
	if (ret < 0)
		return ret;
	state->TimerQueueId = ret;

	ret = OSCreateTimer(0, 0, state->TimerQueueId, EHCI_MSG_TIMER);
	if (ret < 0)
		return ret;
	state->TimerId = ret;

	ret = EhciHardwareInit(state);
	if (ret < 0)
		return ret;

	// Register /dev/usb/ehc before scanning ports so slow/absent USB devices cannot stall boot
	ret = OSRegisterResourceManager(EHCI_DEVICE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	EhciSleep(state, EHCI_POWER_ON_TIME);
	state->PortChange = true;
	HandlePortChanges(state);
	return IPC_SUCCESS;
}

static void HandleRequest(EhciState* state, IpcMessage* message)
{
	bool isAsync = false;
	s32 result = IPC_EINVAL;

	switch (message->Request.Command)
	{
		case IOS_OPEN:
			result = HandleOpen(state, &message->Request);
			break;
		case IOS_CLOSE:
			result = HandleClose(state, &message->Request);
			break;
		case IOS_IOCTL:
			result = HandleIoctl(state, message, &isAsync);
			break;
		case IOS_IOCTLV:
			result = HandleIoctlv(state, &message->Request);
			break;
		default:
			result = IPC_EINVAL;
			break;
	}

	if (!isAsync || result < 0)
		OSResourceReply(message, result);
}

void EhciProcessMessage(EhciState* state, void* rawMessage)
{
	if (rawMessage == EHCI_MSG_IRQ)
		EhciAcknowledgeStatus(state);
	else
		HandleRequest(state, (IpcMessage*)rawMessage);

	// A transfer can notice a change as well
	HandlePortChanges(state);
}

#ifndef EHCI_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: EHC: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = EhciInit(&_ehciState, _ehciQueueBuffer, sizeof(_ehciQueueBuffer) / sizeof(_ehciQueueBuffer[0]),
	                   _ehciIrqQueueBuffer, sizeof(_ehciIrqQueueBuffer) / sizeof(_ehciIrqQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		void* rawMessage = NULL;
		ret = OSReceiveMessage(_ehciState.QueueId, &rawMessage, 0);
		if (ret < 0 || rawMessage == NULL)
			continue;

		EhciProcessMessage(&_ehciState, rawMessage);
	}

	return 0;
}
#endif
