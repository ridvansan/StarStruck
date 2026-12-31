/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usbv5_test - unit tests for IOS58 USB v5 (/dev/usb/ven & /dev/usb/hid)

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ehci.h>
#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/syscalls.h>
#include <ios/usbv5.h>
#include <string.h>

#include "runtime/test.h"
#include "usbv5.h"

// ---- Mock host controllers (/dev/usb/ehc & /dev/usb/oh0) ----

static bool MockEhciHasFlashDrive;
static bool MockOh0HasKeyboard;
static u32 MockLastForwardedIoctl;
static u8 MockLastEndpoint;
static u32 MockResumeCount;
static u32 MockRegisteredCount;

static s32 LastReplyResult;
static IpcMessage* LastReplyMessage;
static u32 ReplyCount;
static s32 NextQueueId;

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, USBV5_VEN_PATH) == 0 || strcmp(devicePath, USBV5_HID_PATH) == 0);
	MockRegisteredCount++;
	return IPC_SUCCESS;
}

s32 OSResourceReply(IpcMessage* message, s32 requestReturnValue)
{
	LastReplyMessage = message;
	LastReplyResult = requestReturnValue;
	ReplyCount++;
	return IPC_SUCCESS;
}

void OSDCFlushRange(const void* start UNUSED, u32 size UNUSED)
{
}

s32 OSOpenFD(const char* path, int mode UNUSED)
{
	if (strcmp(path, EHCI_DEVICE_PATH) == 0)
		return 100;
	if (strcmp(path, "/dev/usb/oh0") == 0)
		return 101;
	if (strcmp(path, "/dev/usb/ehc/0781/5567") == 0)
		return 200;
	if (strcmp(path, "/dev/usb/oh0/046d/c31c") == 0)
		return 201;
	return IPC_ENOENT;
}

s32 OSCloseFD(s32 fd UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSIoctlFD(s32 fd, u32 requestId, void* inBuf UNUSED, u32 inLen UNUSED, void* outBuf UNUSED, u32 outLen UNUSED)
{
	if ((fd == 200 || fd == 201) && (requestId == EHCI_IOCTL_RESUMEDEV || requestId == EHCI_IOCTL_SUSPENDDEV))
	{
		if (requestId == EHCI_IOCTL_RESUMEDEV)
			MockResumeCount++;
		return IPC_SUCCESS;
	}
	return IPC_EINVAL;
}

s32 OSIoctlvFD(s32 fd, u32 requestId, u32 inCount UNUSED, u32 ioCount UNUSED, IoctlvMessageData* vecs)
{
	if (requestId == EHCI_IOCTL_GETDEVLIST)
	{
		EhciDeviceListEntry* out = (EhciDeviceListEntry*)vecs[3].Data;
		u8* cnt = (u8*)vecs[2].Data;
		*cnt = 0;
		if (fd == 100 && MockEhciHasFlashDrive)
		{
			out[0].InterfaceClass = USB_DEVICE_CLASS_MASS_STORAGE;
			out[0].VendorId = 0x0781;
			out[0].ProductId = 0x5567;
			*cnt = 1;
		}
		else if (fd == 101 && MockOh0HasKeyboard)
		{
			out[0].InterfaceClass = USB_DEVICE_CLASS_HID;
			out[0].VendorId = 0x046D;
			out[0].ProductId = 0xC31C;
			*cnt = 1;
		}
		return IPC_SUCCESS;
	}

	MockLastForwardedIoctl = requestId;
	if (requestId == EHCI_IOCTL_CTRLMSG)
	{
		u16 leLen = 0;
		memcpy(&leLen, vecs[4].Data, 2);
		u16 len = __builtin_bswap16(leLen);
		if (vecs[6].Data != NULL && len > 0)
			memset(vecs[6].Data, 0x5B, len);
		return 8 + len;
	}
	if (requestId == EHCI_IOCTL_BLKMSG || requestId == EHCI_IOCTL_INTRMSG)
	{
		MockLastEndpoint = *(u8*)vecs[0].Data;
		u16 len = *(u16*)vecs[1].Data;
		if (vecs[2].Data != NULL && len > 0)
			memset(vecs[2].Data, 0x7E, len);
		return len;
	}

	return IPC_EINVAL;
}

// ---- Helpers ----

static UsbV5State State;
static void* QueueBuf[16];

static void ResetEnv(void)
{
	MockEhciHasFlashDrive = true;
	MockOh0HasKeyboard = false;
	MockLastForwardedIoctl = 0xFFFFFFFFU;
	MockLastEndpoint = 0;
	MockResumeCount = 0;
	MockRegisteredCount = 0;
	LastReplyResult = 0;
	LastReplyMessage = NULL;
	ReplyCount = 0;
	NextQueueId = 0;

	CHECK_EQUAL(UsbV5Init(&State, QueueBuf, 16), IPC_SUCCESS);
	CHECK_EQUAL(MockRegisteredCount, 2U);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	UsbV5ProcessMessage(&State, &msg);
	return LastReplyResult;
}

static s32 SendIoctl(s32 fd, u32 ioctl, void* inBuf, u32 inLen, void* outBuf, u32 outLen)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTL;
	msg.Request.FileDescriptor = fd;
	msg.Request.Message.Ioctl.Ioctl = ioctl;
	msg.Request.Message.Ioctl.InputBuffer = inBuf;
	msg.Request.Message.Ioctl.InputLength = inLen;
	msg.Request.Message.Ioctl.IoBuffer = outBuf;
	msg.Request.Message.Ioctl.IoLength = outLen;
	UsbV5ProcessMessage(&State, &msg);
	return LastReplyResult;
}

// ---- Tests ----

static void TestVersionDeviceChangeAndVenRouting(void)
{
	ResetEnv();
	CHECK_EQUAL(SendOpen(USBV5_VEN_PATH), USBV5_FD_VEN);
	CHECK_EQUAL(SendOpen(USBV5_HID_PATH), USBV5_FD_HID);
	CHECK_EQUAL(SendOpen("/dev/usb/bad"), IPC_ENOENT);

	u32 verBuf[8] ALIGNED(32);
	CHECK_EQUAL(SendIoctl(USBV5_FD_VEN, USBV5_IOCTL_GETVERSION, NULL, 0, verBuf, sizeof(verBuf)), IPC_SUCCESS);
	CHECK_EQUAL(verBuf[0], USBV5_VERSION);

	// GETDEVICECHANGE on /dev/usb/ven returns the EHCI flash drive (non-HID)
	UsbV5DeviceEntry entries[8] ALIGNED(32);
	CHECK_EQUAL(SendIoctl(USBV5_FD_VEN, USBV5_IOCTL_GETDEVICECHANGE, NULL, 0, entries, sizeof(entries)), 1);
	CHECK_EQUAL(entries[0].VendorId, 0x0781U);
	CHECK_EQUAL(entries[0].ProductId, 0x5567U);
	s32 flashDevId = entries[0].DeviceId;

	// GETDEVPARAMS populates USB device descriptor
	u8 devParams[64] ALIGNED(32);
	CHECK_EQUAL(SendIoctl(USBV5_FD_VEN, USBV5_IOCTL_GETDEVPARAMS, &flashDevId, sizeof(flashDevId), devParams,
	                      sizeof(devParams)),
	            IPC_SUCCESS);
	UsbDeviceDescriptor desc;
	memcpy(&desc, devParams + 0x14U, sizeof(desc));
	CHECK_EQUAL(__builtin_bswap16(desc.VendorId), 0x0781U);
	CHECK_EQUAL(__builtin_bswap16(desc.ProductId), 0x5567U);

	// Transfers before RESUME must fail (IOS58 rule!)
	UsbV5RequestHeader hdr ALIGNED(32);
	memset(&hdr, 0, sizeof(hdr));
	hdr.DeviceId = flashDevId;
	hdr.Bulk.Endpoint = 0x81;
	hdr.Bulk.Length = 16;
	u8 data[16] ALIGNED(32);
	IoctlvMessageData bulkVecs[2] = { { &hdr, sizeof(hdr) }, { data, sizeof(data) } };
	IpcMessage bulkMsg;
	memset(&bulkMsg, 0, sizeof(bulkMsg));
	bulkMsg.Request.Command = IOS_IOCTLV;
	bulkMsg.Request.FileDescriptor = USBV5_FD_VEN;
	bulkMsg.Request.Message.Ioctlv.Ioctl = USBV5_IOCTL_BULKMSG;
	bulkMsg.Request.Message.Ioctlv.InputArgc = 1;
	bulkMsg.Request.Message.Ioctlv.IoArgc = 1;
	bulkMsg.Request.Message.Ioctlv.MessageData = bulkVecs;
	UsbV5ProcessMessage(&State, &bulkMsg);
	CHECK_EQUAL(LastReplyResult, IPC_EINVAL);

	// Resume device, then bulk + control transfers succeed via EHCI
	u32 resumeArgs[8] ALIGNED(32) = { (u32)flashDevId, 0, 1 };
	CHECK_EQUAL(SendIoctl(USBV5_FD_VEN, USBV5_IOCTL_SUSPEND_RESUME, resumeArgs, sizeof(resumeArgs), NULL, 0),
	            IPC_SUCCESS);
	CHECK_EQUAL(MockResumeCount, 1U);

	UsbV5ProcessMessage(&State, &bulkMsg);
	CHECK_EQUAL(LastReplyResult, 16);
	CHECK_EQUAL(MockLastForwardedIoctl, EHCI_IOCTL_BLKMSG);
	CHECK_EQUAL(MockLastEndpoint, 0x81U);
	CHECK_EQUAL(data[0], 0x7E);
}

static void TestAsyncHidHotplugAndShutdown(void)
{
	ResetEnv();

	// No HID device attached yet -> GETDEVICECHANGE on /dev/usb/hid blocks asynchronously
	UsbV5DeviceEntry hidEntries[8] ALIGNED(32);
	IpcMessage waitMsg;
	memset(&waitMsg, 0, sizeof(waitMsg));
	waitMsg.Request.Command = IOS_IOCTL;
	waitMsg.Request.FileDescriptor = USBV5_FD_HID;
	waitMsg.Request.Message.Ioctl.Ioctl = USBV5_IOCTL_GETDEVICECHANGE;
	waitMsg.Request.Message.Ioctl.IoBuffer = hidEntries;
	waitMsg.Request.Message.Ioctl.IoLength = sizeof(hidEntries);

	u32 before = ReplyCount;
	UsbV5ProcessMessage(&State, &waitMsg);
	CHECK_EQUAL(ReplyCount, before); // Pending!

	// Plug in USB HID keyboard on OH0 -> RefreshDevices completes pending HID waiter!
	MockOh0HasKeyboard = true;
	UsbV5RefreshDevices(&State);
	CHECK_EQUAL(ReplyCount, before + 1);
	CHECK(LastReplyMessage == &waitMsg);
	CHECK_EQUAL(LastReplyResult, 1);
	CHECK_EQUAL(hidEntries[0].VendorId, 0x046DU);
	CHECK_EQUAL(hidEntries[0].ProductId, 0xC31CU);

	// Next GETDEVICECHANGE blocks again, then SHUTDOWN cancels it with IPC_ENOENT
	before = ReplyCount;
	UsbV5ProcessMessage(&State, &waitMsg);
	CHECK_EQUAL(ReplyCount, before);

	CHECK_EQUAL(SendIoctl(USBV5_FD_HID, USBV5_IOCTL_SHUTDOWN, NULL, 0, NULL, 0), IPC_SUCCESS);
	CHECK_EQUAL(ReplyCount, before + 2);
}

int main(void)
{
	TestVersionDeviceChangeAndVenRouting();
	TestAsyncHidHotplugAndShutdown();
	return TestFinish("usbv5");
}
