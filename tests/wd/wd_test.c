/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	wd_test - unit tests for WD (/dev/net/wd/command) wireless management

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/syscalls.h>
#include <ios/wd.h>
#include <ios/wl.h>
#include <string.h>

#include "runtime/test.h"
#include "wd.h"

// ---- Mock /dev/wl0 & IOS syscalls ----

static bool MockWlLinkUp;
static u32 MockWlTxCount;
static s32 LastReplyResult;
static u32 ReplyCount;
static s32 NextQueueId;

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, WD_DEVICE_PATH) == 0);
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
	if (strcmp(path, WL_DEVICE_PATH) == 0)
		return 30;
	return IPC_ENOENT;
}

s32 OSCloseFD(s32 fd UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSIoctlFD(s32 fd, u32 requestId, void* inBuf UNUSED, u32 inLen UNUSED, void* outBuf, u32 outLen)
{
	if (fd != 30)
		return IPC_EINVAL;

	if (requestId == IOCTL_WL_GET_MAC && outLen >= 6)
	{
		const u8 mac[6] = { 0x00, 0x17, 0xAB, 0xDE, 0xAD, 0x01 };
		memcpy(outBuf, mac, 6);
		return IPC_SUCCESS;
	}
	if (requestId == IOCTL_WL_GET_STATUS && outLen >= sizeof(WlStatus))
	{
		WlStatus st;
		memset(&st, 0, sizeof(st));
		st.Initialized = 1;
		st.ChipId = WL_BCM4318_CHIP_ID;
		st.LinkUp = MockWlLinkUp ? 1U : 0U;
		memcpy(outBuf, &st, sizeof(st));
		return IPC_SUCCESS;
	}
	if (requestId == IOCTL_WL_ASSOC)
	{
		MockWlLinkUp = true;
		return IPC_SUCCESS;
	}
	if (requestId == IOCTL_WL_DISASSOC)
	{
		MockWlLinkUp = false;
		return IPC_SUCCESS;
	}
	return IPC_EINVAL;
}

s32 OSIoctlvFD(s32 fd, u32 requestId, u32 inCount UNUSED, u32 ioCount UNUSED, IoctlvMessageData* vecs)
{
	if (fd == 30 && requestId == IOCTLV_WL_SEND_FRAME)
	{
		MockWlTxCount++;
		return (s32)vecs[0].Length;
	}
	return IPC_EINVAL;
}

// ---- Tests ----

static WdState State;
static void* QueueBuf[16];

static s32 SendIoctlv(u32 ioctl, u32 inCount, u32 ioCount, IoctlvMessageData* vecs)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = WD_FD_HANDLE;
	msg.Request.Message.Ioctlv.Ioctl = ioctl;
	msg.Request.Message.Ioctlv.InputArgc = inCount;
	msg.Request.Message.Ioctlv.IoArgc = ioCount;
	msg.Request.Message.Ioctlv.MessageData = vecs;
	WdProcessMessage(&State, &msg);
	return LastReplyResult;
}

static void TestWdLifecycleScanAssocAndFrame(void)
{
	MockWlLinkUp = false;
	MockWlTxCount = 0;
	LastReplyResult = 0;
	ReplyCount = 0;
	NextQueueId = 0;
	CHECK_EQUAL(WdInit(&State, QueueBuf, 16), IPC_SUCCESS);

	// Open in DS Download Play mode
	IpcMessage openMsg;
	memset(&openMsg, 0, sizeof(openMsg));
	openMsg.Request.Command = IOS_OPEN;
	openMsg.Request.Message.Open.Filepath = WD_DEVICE_PATH;
	openMsg.Request.Message.Open.Mode = WD_MODE_DS_DOWNLOAD;
	WdProcessMessage(&State, &openMsg);
	CHECK_EQUAL(LastReplyResult, WD_FD_HANDLE);
	CHECK_EQUAL(SendIoctlv(IOCTLV_WD_GET_MODE, 0, 0, NULL), (s32)WD_MODE_DS_DOWNLOAD);

	// GET_INFO queries /dev/wl0 MAC & BCM4318 ChipId
	WdInfo info;
	IoctlvMessageData infoVec[1] = { { &info, sizeof(info) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_WD_GET_INFO, 0, 1, infoVec), IPC_SUCCESS);
	CHECK_EQUAL(info.ChipId, WL_BCM4318_CHIP_ID);
	CHECK_EQUAL(info.MacAddress[0], 0x00U);
	CHECK_EQUAL(info.MacAddress[2], 0xABU);
	CHECK_EQUAL(info.Mode, (u16)WD_MODE_DS_DOWNLOAD);

	// Populate a scanned AP and verify WD_SCAN returns it
	State.BssCount = 1;
	memcpy(State.BssList[0].Ssid, "HomeAP", 6);
	State.BssList[0].SsidLength = 6;
	State.BssList[0].Channel = 6;
	WdBssInfo scanOut[4];
	IoctlvMessageData scanVec[1] = { { scanOut, sizeof(scanOut) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_WD_SCAN, 0, 1, scanVec), 1);
	CHECK_BYTES(scanOut[0].Ssid, "HomeAP", 6);

	// Assoc via WD forwards to WL and updates link state
	WlAssocRequest req;
	memset(&req, 0, sizeof(req));
	req.Channel = 6;
	req.SsidLength = 6;
	memcpy(req.Ssid, "HomeAP", 6);
	IoctlvMessageData assocVec[1] = { { &req, sizeof(req) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_WD_ASSOC, 1, 0, assocVec), IPC_SUCCESS);
	CHECK_EQUAL(SendIoctlv(IOCTLV_WD_GET_LINKSTATE, 0, 0, NULL), 1);

	// MP_SEND_FRAME forwards to /dev/wl0
	u8 frame[48] ALIGNED(32);
	memset(frame, 0xCC, sizeof(frame));
	IoctlvMessageData txVec[1] = { { frame, sizeof(frame) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_WD_MP_SEND_FRAME, 1, 0, txVec), 48);
	CHECK_EQUAL(MockWlTxCount, 1U);

	// Disassoc drops link
	CHECK_EQUAL(SendIoctlv(IOCTLV_WD_DISASSOC, 0, 0, NULL), IPC_SUCCESS);
	CHECK_EQUAL(SendIoctlv(IOCTLV_WD_GET_LINKSTATE, 0, 0, NULL), 0);
}

int main(void)
{
	TestWdLifecycleScanAssocAndFrame();
	return TestFinish("wd");
}
