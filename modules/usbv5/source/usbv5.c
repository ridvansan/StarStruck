/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usbv5 - IOS58 USB v5 (/dev/usb/ven & /dev/usb/hid) resource manager

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/printk.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "usbv5.h"

#ifndef USBV5_TEST_BUILD
static UsbV5State _usbV5State;
static void* _usbV5QueueBuffer[16] ALIGNED(16);
#endif

static const char* HostPath(UsbV5HostKind host)
{
	return (host == UsbHostEhci) ? EHCI_DEVICE_PATH : "/dev/usb/oh0";
}

static UsbV5EndpointState* GetEndpointState(UsbV5State* state, s32 fd)
{
	if (fd == USBV5_FD_VEN)
		return &state->Ven;
	if (fd == USBV5_FD_HID)
		return &state->Hid;
	return NULL;
}

static UsbV5Device* FindDeviceById(UsbV5State* state, s32 deviceId, bool expectHid)
{
	for (u32 i = 0; i < USBV5_MAX_DEVICES; i++)
	{
		UsbV5Device* dev = &state->Devices[i];
		if (dev->Present && dev->DeviceId == deviceId && dev->IsHid == expectHid)
			return dev;
	}
	return NULL;
}

static s32 EnsureHostFd(UsbV5Device* dev)
{
	if (dev->HostFd >= 0)
		return dev->HostFd;

	char path[48];
	snprintf(path, sizeof(path), "%s/%04x/%04x", HostPath(dev->Host), dev->VendorId, dev->ProductId);
	s32 fd = OSOpenFD(path, 0);
	if (fd >= 0)
		dev->HostFd = fd;
	return fd;
}

static s32 FillDeviceChangeList(const UsbV5State* state, bool isHid, void* outBuf, u32 outLen)
{
	if (outBuf == NULL || outLen < sizeof(UsbV5DeviceEntry))
		return IPC_EINVAL;

	u32 maxEntries = outLen / sizeof(UsbV5DeviceEntry);
	UsbV5DeviceEntry* entries = (UsbV5DeviceEntry*)outBuf;
	memset(outBuf, 0, outLen);

	u32 count = 0;
	for (u32 i = 0; i < USBV5_MAX_DEVICES && count < maxEntries; i++)
	{
		const UsbV5Device* d = &state->Devices[i];
		if (!d->Present || d->IsHid != isHid)
			continue;
		entries[count].DeviceId = d->DeviceId;
		entries[count].VendorId = d->VendorId;
		entries[count].ProductId = d->ProductId;
		entries[count].Token = (u32)d->Host;
		count++;
	}

	OSDCFlushRange(outBuf, outLen);
	return (s32)count;
}

static void CompletePendingChangeIfReady(UsbV5State* state, bool isHid)
{
	UsbV5EndpointState* ep = isHid ? &state->Hid : &state->Ven;
	if (!ep->DeviceChangeDirty || ep->PendingChangeMsg == NULL)
		return;

	IpcMessage* msg = ep->PendingChangeMsg;
	ep->PendingChangeMsg = NULL;
	ep->DeviceChangeDirty = false;
	s32 count = FillDeviceChangeList(state, isHid, msg->Request.Message.Ioctl.IoBuffer,
	                                 msg->Request.Message.Ioctl.IoLength);
	OSResourceReply(msg, count);
}

static void PollHostController(UsbV5State* state, UsbV5HostKind host)
{
	s32 hubFd = OSOpenFD(HostPath(host), 0);
	if (hubFd < 0)
		return;

	u8 maxEnt = 8;
	u8 ifaceClass = 0;
	u8 count = 0;
	EhciDeviceListEntry list[8] ALIGNED(32);
	memset(list, 0, sizeof(list));

	IoctlvMessageData vecs[4];
	vecs[0].Data = &maxEnt;
	vecs[0].Length = 1;
	vecs[1].Data = &ifaceClass;
	vecs[1].Length = 1;
	vecs[2].Data = &count;
	vecs[2].Length = 1;
	vecs[3].Data = list;
	vecs[3].Length = sizeof(list);

	s32 ret = OSIoctlvFD(hubFd, EHCI_IOCTL_GETDEVLIST, 2, 2, vecs);
	OSCloseFD(hubFd);
	if (ret < 0)
		return;

	if (count > 8)
		count = 8;

	for (u8 i = 0; i < count; i++)
	{
		bool exists = false;
		for (u32 s = 0; s < USBV5_MAX_DEVICES; s++)
		{
			UsbV5Device* d = &state->Devices[s];
			if (d->Present && d->Host == host && d->VendorId == list[i].VendorId && d->ProductId == list[i].ProductId)
			{
				exists = true;
				break;
			}
		}
		if (exists)
			continue;

		for (u32 s = 0; s < USBV5_MAX_DEVICES; s++)
		{
			UsbV5Device* d = &state->Devices[s];
			if (d->Present)
				continue;
			memset(d, 0, sizeof(*d));
			d->Present = true;
			d->Host = host;
			d->HostFd = -1;
			d->DeviceId = ++state->NextDeviceId;
			d->VendorId = list[i].VendorId;
			d->ProductId = list[i].ProductId;
			d->InterfaceClass = list[i].InterfaceClass;
			d->IsHid = (list[i].InterfaceClass == USB_DEVICE_CLASS_HID);
			if (d->IsHid)
				state->Hid.DeviceChangeDirty = true;
			else
				state->Ven.DeviceChangeDirty = true;
			break;
		}
	}
}

void UsbV5RefreshDevices(UsbV5State* state)
{
	PollHostController(state, UsbHostEhci);
	PollHostController(state, UsbHostOh0);
	CompletePendingChangeIfReady(state, false);
	CompletePendingChangeIfReady(state, true);
}

static s32 ForwardControlTransfer(UsbV5Device* dev, u8 reqType, u8 req, u16 val, u16 idx, u16 len, void* data)
{
	s32 hostFd = EnsureHostFd(dev);
	if (hostFd < 0)
		return hostFd;

	u16 leVal = __builtin_bswap16(val);
	u16 leIdx = __builtin_bswap16(idx);
	u16 leLen = __builtin_bswap16(len);
	u8 ep0 = 0;

	IoctlvMessageData vecs[7];
	vecs[0].Data = &reqType;
	vecs[0].Length = 1;
	vecs[1].Data = &req;
	vecs[1].Length = 1;
	vecs[2].Data = &leVal;
	vecs[2].Length = 2;
	vecs[3].Data = &leIdx;
	vecs[3].Length = 2;
	vecs[4].Data = &leLen;
	vecs[4].Length = 2;
	vecs[5].Data = &ep0;
	vecs[5].Length = 1;
	vecs[6].Data = data;
	vecs[6].Length = len;

	return OSIoctlvFD(hostFd, EHCI_IOCTL_CTRLMSG, 6, 1, vecs);
}

static s32 ForwardDataTransfer(UsbV5Device* dev, u32 hostIoctl, u8 endpoint, u16 len, void* data)
{
	s32 hostFd = EnsureHostFd(dev);
	if (hostFd < 0)
		return hostFd;

	IoctlvMessageData vecs[3];
	vecs[0].Data = &endpoint;
	vecs[0].Length = 1;
	vecs[1].Data = &len;
	vecs[1].Length = 2;
	vecs[2].Data = data;
	vecs[2].Length = len;

	return OSIoctlvFD(hostFd, hostIoctl, 2, 1, vecs);
}

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, USBV5_VEN_PATH) == 0)
		return USBV5_FD_VEN;
	if (strcmp(path, USBV5_HID_PATH) == 0)
		return USBV5_FD_HID;

	return IPC_ENOENT;
}

static s32 HandleClose(UsbV5State* state, const IpcRequest* request)
{
	UsbV5EndpointState* ep = GetEndpointState(state, request->FileDescriptor);
	if (ep == NULL)
		return IPC_EINVAL;

	if (ep->PendingChangeMsg != NULL)
	{
		IpcMessage* pending = ep->PendingChangeMsg;
		ep->PendingChangeMsg = NULL;
		OSResourceReply(pending, IPC_ENOENT);
	}
	return IPC_SUCCESS;
}

static s32 HandleIoctl(UsbV5State* state, IpcMessage* message, bool* isAsync)
{
	s32 fd = message->Request.FileDescriptor;
	UsbV5EndpointState* ep = GetEndpointState(state, fd);
	if (ep == NULL)
		return IPC_EINVAL;

	bool isHid = (fd == USBV5_FD_HID);
	const IoctlMessage* ioctl = &message->Request.Message.Ioctl;

	switch (ioctl->Ioctl)
	{
		case USBV5_IOCTL_GETVERSION:
		{
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(u32))
				return IPC_EINVAL;
			memset(ioctl->IoBuffer, 0, ioctl->IoLength);
			*(u32*)ioctl->IoBuffer = USBV5_VERSION;
			OSDCFlushRange(ioctl->IoBuffer, ioctl->IoLength);
			return IPC_SUCCESS;
		}

		case USBV5_IOCTL_GETDEVICECHANGE:
		{
			if (ioctl->IoBuffer == NULL || ioctl->IoLength < sizeof(UsbV5DeviceEntry))
				return IPC_EINVAL;

			UsbV5RefreshDevices(state);
			if (ep->DeviceChangeDirty)
			{
				ep->DeviceChangeDirty = false;
				return FillDeviceChangeList(state, isHid, ioctl->IoBuffer, ioctl->IoLength);
			}

			if (ep->PendingChangeMsg != NULL)
				return IPC_EEXIST;

			ep->PendingChangeMsg = message;
			*isAsync = true;
			return IPC_SUCCESS;
		}

		case USBV5_IOCTL_SHUTDOWN:
		{
			ep->ShutDown = true;
			if (ep->PendingChangeMsg != NULL)
			{
				IpcMessage* pending = ep->PendingChangeMsg;
				ep->PendingChangeMsg = NULL;
				OSResourceReply(pending, IPC_ENOENT);
			}
			return IPC_SUCCESS;
		}

		case USBV5_IOCTL_GETDEVPARAMS:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(s32) || ioctl->IoBuffer == NULL ||
			    ioctl->IoLength < 0x18U)
				return IPC_EINVAL;

			s32 devId = *(const s32*)ioctl->InputBuffer;
			UsbV5Device* dev = FindDeviceById(state, devId, isHid);
			if (dev == NULL)
				return IPC_ENOENT;

			u8* out = (u8*)ioctl->IoBuffer;
			memset(out, 0, ioctl->IoLength);
			memcpy(out, &dev->DeviceId, sizeof(s32));

			// Populate minimal USB device descriptor at +0x14 (libogc UsbDeviceInfo layout)
			if (ioctl->IoLength >= 0x14U + sizeof(UsbDeviceDescriptor))
			{
				UsbDeviceDescriptor desc;
				memset(&desc, 0, sizeof(desc));
				desc.Length = sizeof(desc);
				desc.DescriptorType = USB_DT_DEVICE;
				desc.USB = (dev->Host == UsbHostEhci) ? __builtin_bswap16(0x0200) : __builtin_bswap16(0x0110);
				desc.DeviceClass = dev->InterfaceClass;
				desc.MaxPacketSize0 = 64;
				desc.VendorId = __builtin_bswap16(dev->VendorId);
				desc.ProductId = __builtin_bswap16(dev->ProductId);
				desc.NumberOfConfigurations = 1;
				memcpy(out + 0x14U, &desc, sizeof(desc));
			}

			OSDCFlushRange(out, ioctl->IoLength);
			return IPC_SUCCESS;
		}

		case USBV5_IOCTL_ATTACHFINISH:
			return IPC_SUCCESS;

		case USBV5_IOCTL_SETALTERNATE:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(UsbV5RequestHeader))
				return IPC_EINVAL;
			const UsbV5RequestHeader* hdr = (const UsbV5RequestHeader*)ioctl->InputBuffer;
			UsbV5Device* dev = FindDeviceById(state, hdr->DeviceId, isHid);
			if (dev == NULL)
				return IPC_ENOENT;
			dev->AlternateSetting = hdr->Alt.AlternateSetting;
			return ForwardControlTransfer(dev, USB_DIR_OUT | USB_TYPE_STANDARD | USB_RECIP_INTERFACE,
			                              USB_REQ_SET_INTERFACE, dev->AlternateSetting, 0, 0, NULL);
		}

		case USBV5_IOCTL_SUSPEND_RESUME:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < 12U)
				return IPC_EINVAL;
			const u32* words = (const u32*)ioctl->InputBuffer;
			s32 devId = (s32)words[0];
			bool resume = (words[2] != 0);
			UsbV5Device* dev = FindDeviceById(state, devId, isHid);
			if (dev == NULL)
				return IPC_ENOENT;

			dev->Resumed = resume;
			s32 hostFd = EnsureHostFd(dev);
			if (hostFd < 0)
				return IPC_SUCCESS;
			return OSIoctlFD(hostFd, resume ? EHCI_IOCTL_RESUMEDEV : EHCI_IOCTL_SUSPENDDEV, NULL, 0, NULL, 0);
		}

		case USBV5_IOCTL_CANCELENDPOINT:
		{
			if (ioctl->InputBuffer == NULL || ioctl->InputLength < sizeof(s32))
				return IPC_EINVAL;
			s32 devId = *(const s32*)ioctl->InputBuffer;
			if (FindDeviceById(state, devId, isHid) == NULL)
				return IPC_ENOENT;
			return IPC_SUCCESS;
		}

		default:
			return IPC_EINVAL;
	}
}

static s32 HandleIoctlv(UsbV5State* state, const IpcRequest* request)
{
	s32 fd = request->FileDescriptor;
	if (GetEndpointState(state, fd) == NULL)
		return IPC_EINVAL;

	bool isHid = (fd == USBV5_FD_HID);
	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	const IoctlvMessageData* vec = ioctlv->MessageData;

	if (ioctlv->InputArgc < 1 || vec[0].Data == NULL || vec[0].Length < USBV5_HEADER_SIZE)
		return IPC_EINVAL;

	const UsbV5RequestHeader* hdr = (const UsbV5RequestHeader*)vec[0].Data;
	UsbV5Device* dev = FindDeviceById(state, hdr->DeviceId, isHid);
	if (dev == NULL)
		return IPC_ENOENT;

	if (!dev->Resumed)
		return IPC_EINVAL;

	void* payload = (ioctlv->InputArgc + ioctlv->IoArgc > 1) ? vec[1].Data : NULL;
	u32 payloadLen = (ioctlv->InputArgc + ioctlv->IoArgc > 1) ? vec[1].Length : 0;

	switch (ioctlv->Ioctl)
	{
		case USBV5_IOCTL_CTRLMSG:
		{
			if (hdr->Control.Length > payloadLen)
				return IPC_EINVAL;
			return ForwardControlTransfer(dev, hdr->Control.RequestType, hdr->Control.Request, hdr->Control.Value,
			                              hdr->Control.Index, hdr->Control.Length, payload);
		}

		case USBV5_IOCTL_BULKMSG:
		{
			if (hdr->Bulk.Length > payloadLen)
				return IPC_EINVAL;
			return ForwardDataTransfer(dev, EHCI_IOCTL_BLKMSG, hdr->Bulk.Endpoint, (u16)hdr->Bulk.Length, payload);
		}

		case USBV5_IOCTL_INTRMSG:
		{
			if (hdr->Intr.Length > payloadLen)
				return IPC_EINVAL;
			return ForwardDataTransfer(dev, EHCI_IOCTL_INTRMSG, hdr->Intr.Endpoint, (u16)hdr->Intr.Length, payload);
		}

		case USBV5_IOCTL_ISOMSG:
			return IPC_SUCCESS;

		default:
			return IPC_EINVAL;
	}
}

s32 UsbV5Init(UsbV5State* state, void** queueBuf, u32 queueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	for (u32 i = 0; i < USBV5_MAX_DEVICES; i++)
		state->Devices[i].HostFd = -1;

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSRegisterResourceManager(USBV5_VEN_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	ret = OSRegisterResourceManager(USBV5_HID_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void UsbV5ProcessMessage(UsbV5State* state, IpcMessage* message)
{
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

#ifndef USBV5_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: USB: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = UsbV5Init(&_usbV5State, _usbV5QueueBuffer, sizeof(_usbV5QueueBuffer) / sizeof(_usbV5QueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		IpcMessage* message = NULL;
		ret = OSReceiveMessage(_usbV5State.QueueId, &message, 0);
		if (ret < 0 || message == NULL)
			continue;

		UsbV5ProcessMessage(&_usbV5State, message);
	}

	return 0;
}
#endif
