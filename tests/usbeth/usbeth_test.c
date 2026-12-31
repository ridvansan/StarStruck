/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usbeth_test - unit tests for USBEth (/dev/net/usbeth/top) ASIX AX88772 driver

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ehci.h>
#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/syscalls.h>
#include <ios/usbeth.h>
#include <string.h>

#include "runtime/test.h"
#include "usbeth.h"

// ---- Mock ASIX AX88772 USB device ----

static bool MockLinkUp;
static u8 MockWireBuf[256];
static u32 MockWireLen;
static bool MockCorruptHeader;
static s32 LastReplyResult;
static u32 ReplyCount;
static s32 NextQueueId;

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, USBETH_DEVICE_PATH) == 0);
	return IPC_SUCCESS;
}

s32 OSResourceReply(IpcMessage* message UNUSED, s32 requestReturnValue)
{
	LastReplyResult = requestReturnValue;
	ReplyCount++;
	return IPC_SUCCESS;
}

void OSDCFlushRange(const void* start UNUSED, u32 size UNUSED)
{
}

s32 OSOpenFD(const char* path, int mode UNUSED)
{
	if (strcmp(path, "/dev/usb/ehc/0b95/7720") == 0)
		return 40;
	return IPC_ENOENT;
}

s32 OSCloseFD(s32 fd UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSIoctlvFD(s32 fd, u32 requestId, u32 inCount UNUSED, u32 ioCount UNUSED, IoctlvMessageData* vecs)
{
	if (fd != 40)
		return IPC_EINVAL;

	if (requestId == EHCI_IOCTL_CTRLMSG)
	{
		u8 cmd = *(u8*)vecs[1].Data;
		u16 leLen = 0;
		memcpy(&leLen, vecs[4].Data, 2);
		u16 len = __builtin_bswap16(leLen);

		if (cmd == AX_CMD_READ_NODE_ID && len == 6)
		{
			const u8 mac[6] = { 0x00, 0x1E, 0x35, 0x11, 0x22, 0x33 };
			memcpy(vecs[6].Data, mac, 6);
		}
		else if (cmd == AX_CMD_READ_MII_REG && len == 2)
		{
			u16 bmsr = MockLinkUp ? (0x7800U | AX_BMSR_LINK_UP) : 0x7800U;
			u8* out = (u8*)vecs[6].Data;
			out[0] = (u8)(bmsr & 0xFF);
			out[1] = (u8)(bmsr >> 8);
		}
		return 8 + len;
	}

	if (requestId == EHCI_IOCTL_BLKMSG)
	{
		u8 ep = *(u8*)vecs[0].Data;
		u16 len = *(u16*)vecs[1].Data;
		if (ep == AX_EP_BULK_OUT)
		{
			u32 n = len < sizeof(MockWireBuf) ? len : sizeof(MockWireBuf);
			memcpy(MockWireBuf, vecs[2].Data, n);
			MockWireLen = n;
			return (s32)n;
		}
		if (ep == AX_EP_BULK_IN)
		{
			u32 n = len < MockWireLen ? len : MockWireLen;
			memcpy(vecs[2].Data, MockWireBuf, n);
			if (MockCorruptHeader && n >= 4)
				((u8*)vecs[2].Data)[2] ^= 0xFF;
			return (s32)n;
		}
	}

	return IPC_EINVAL;
}

// ---- Tests ----

static UsbEthState State;
static void* QueueBuf[16];

static s32 SendIoctl(u32 ioctl, void* outBuf, u32 outLen)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTL;
	msg.Request.FileDescriptor = USBETH_FD_HANDLE;
	msg.Request.Message.Ioctl.Ioctl = ioctl;
	msg.Request.Message.Ioctl.IoBuffer = outBuf;
	msg.Request.Message.Ioctl.IoLength = outLen;
	UsbEthProcessMessage(&State, &msg);
	return LastReplyResult;
}

static void TestAx88772InitLinkAndFrameLoopback(void)
{
	MockLinkUp = true;
	MockWireLen = 0;
	MockCorruptHeader = false;
	LastReplyResult = 0;
	ReplyCount = 0;
	NextQueueId = 0;

	CHECK_EQUAL(UsbEthInit(&State, QueueBuf, 16), IPC_SUCCESS);

	// Init adapter & read MAC from AX88772
	CHECK_EQUAL(SendIoctl(IOCTL_USBETH_INIT, NULL, 0), IPC_SUCCESS);
	CHECK(State.Initialized);

	u8 mac[6];
	CHECK_EQUAL(SendIoctl(IOCTL_USBETH_GETMAC, mac, sizeof(mac)), IPC_SUCCESS);
	const u8 expMac[6] = { 0x00, 0x1E, 0x35, 0x11, 0x22, 0x33 };
	CHECK_BYTES(mac, expMac, 6);

	// Link status from MII BMSR
	u32 linkOut = 0;
	CHECK_EQUAL(SendIoctl(IOCTL_USBETH_GETLINK, &linkOut, sizeof(linkOut)), 1);
	CHECK_EQUAL(linkOut, 1U);
	MockLinkUp = false;
	CHECK_EQUAL(SendIoctl(IOCTL_USBETH_GETLINK, &linkOut, sizeof(linkOut)), 0);
	CHECK_EQUAL(linkOut, 0U);

	// Send Ethernet frame -> AX88772 4-byte framing header verified -> Recv frame matches!
	u8 txFrame[60] ALIGNED(32);
	u8 rxFrame[60] ALIGNED(32);
	for (u32 i = 0; i < 60; i++)
		txFrame[i] = (u8)(0x10 + i);
	memset(rxFrame, 0, sizeof(rxFrame));

	IoctlvMessageData txVec[1] = { { txFrame, 60 } };
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = USBETH_FD_HANDLE;
	msg.Request.Message.Ioctlv.Ioctl = IOCTLV_USBETH_SEND_FRAME;
	msg.Request.Message.Ioctlv.InputArgc = 1;
	msg.Request.Message.Ioctlv.MessageData = txVec;
	UsbEthProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, 60);
	CHECK_EQUAL(MockWireLen, 64U);

	IoctlvMessageData rxVec[1] = { { rxFrame, 60 } };
	msg.Request.Message.Ioctlv.Ioctl = IOCTLV_USBETH_RECV_FRAME;
	msg.Request.Message.Ioctlv.InputArgc = 0;
	msg.Request.Message.Ioctlv.IoArgc = 1;
	msg.Request.Message.Ioctlv.MessageData = rxVec;
	UsbEthProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, 60);
	CHECK_BYTES(rxFrame, txFrame, 60);

	// Corrupted AX88772 complement header rejected
	MockCorruptHeader = true;
	UsbEthProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, IOS_EIO);
	MockCorruptHeader = false;

	CHECK_EQUAL(SendIoctl(IOCTL_USBETH_SHUTDOWN, NULL, 0), IPC_SUCCESS);
	CHECK(!State.Initialized);
}

int main(void)
{
	TestAx88772InitLinkAndFrameLoopback();
	return TestFinish("usbeth");
}
