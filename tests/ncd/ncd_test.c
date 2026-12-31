/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ncd_test - unit tests for the NCD module (/dev/net/ncd/manage)

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/keyring.h>
#include <ios/ncd.h>
#include <ios/syscalls.h>
#include <string.h>

#include "ncd.h"
#include "runtime/test.h"

// ---- Mock NAND & IOS syscalls ----

static u8 MockNandConfig[NCD_CONFIG_SIZE] ALIGNED(32);
static bool MockNandExists;
static u32 MockNandWriteCount;
static u32 MockNgId;

static s32 LastReplyResult;
static u32 ReplyCount;
static s32 NextQueueId;

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, NCD_DEVICE_PATH) == 0);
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

s32 OSGetIOSCData(u32 keyHandle, u32* value)
{
	if (keyHandle == KEYRING_CONST_NG_ID && value != NULL)
	{
		*value = MockNgId;
		return IPC_SUCCESS;
	}
	return IPC_EINVAL;
}

s32 OSOpenFD(const char* path, int mode)
{
	if (strcmp(path, NCD_CONFIG_FILE_PATH) != 0)
		return IPC_ENOENT;
	if (mode == 1 && !MockNandExists)
		return IPC_ENOENT;
	return 10;
}

s32 OSCloseFD(s32 fd UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSReadFD(s32 fd, void* buf, u32 len)
{
	if (fd != 10 || !MockNandExists || len > NCD_CONFIG_SIZE)
		return IPC_EINVAL;
	memcpy(buf, MockNandConfig, len);
	return (s32)len;
}

s32 OSWriteFD(s32 fd, const void* buf, u32 len)
{
	if (fd != 10 || len > NCD_CONFIG_SIZE)
		return IPC_EINVAL;
	memcpy(MockNandConfig, buf, len);
	MockNandExists = true;
	MockNandWriteCount++;
	return (s32)len;
}

// ---- Helpers ----

static NcdState State;
static void* QueueBuf[16];

static void ResetEnv(bool withExistingConfig)
{
	memset(MockNandConfig, 0, sizeof(MockNandConfig));
	MockNandExists = withExistingConfig;
	MockNandWriteCount = 0;
	MockNgId = 0x04A1B2C3U;

	if (withExistingConfig)
	{
		for (u32 i = 0; i < NCD_CONFIG_SIZE; i++)
			MockNandConfig[i] = (u8)((i * 7 + 3) & 0xFF);
	}

	LastReplyResult = 0;
	ReplyCount = 0;
	NextQueueId = 0;

	CHECK_EQUAL(NcdInit(&State, QueueBuf, 16), IPC_SUCCESS);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	u32 before = ReplyCount;
	NcdProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

static s32 SendIoctlv(u32 ioctl, u32 inCount, u32 ioCount, IoctlvMessageData* vecs)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = NCD_FD_HANDLE;
	msg.Request.Message.Ioctlv.Ioctl = ioctl;
	msg.Request.Message.Ioctlv.InputArgc = inCount;
	msg.Request.Message.Ioctlv.IoArgc = ioCount;
	msg.Request.Message.Ioctlv.MessageData = vecs;
	u32 before = ReplyCount;
	NcdProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

// ---- Tests ----

static void TestOpenCloseAndMac(void)
{
	ResetEnv(true);
	CHECK_EQUAL(SendOpen(NCD_DEVICE_PATH), NCD_FD_HANDLE);
	CHECK_EQUAL(SendOpen("/dev/net/ncd/other"), IPC_ENOENT);

	u8 status[NCD_STATUS_BUFFER_SIZE] ALIGNED(32);
	u8 mac[NCD_MAC_ADDRESS_SIZE] ALIGNED(4);
	memset(status, 0xFF, sizeof(status));
	memset(mac, 0, sizeof(mac));

	IoctlvMessageData vecs[2] = {
		{ status, sizeof(status) },
		{ mac, sizeof(mac) },
	};
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_GETWIRELESSMAC, 0, 2, vecs), IPC_SUCCESS);
	CHECK_EQUAL(*(s32*)status, NCD_SUCCESS);

	const u8 expectedMac[6] = { 0x00, 0x17, 0xAB, 0xA1, 0xB2, 0xC3 };
	CHECK_BYTES(mac, expectedMac, sizeof(expectedMac));
}

static void TestWirelessLockUnlock(void)
{
	ResetEnv(false);
	u8 status[NCD_STATUS_BUFFER_SIZE] ALIGNED(32);
	IoctlvMessageData lockVec[1] = { { status, sizeof(status) } };

	// First lock succeeds and returns lockId == 1
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_LOCKWIRELESS, 0, 1, lockVec), IPC_SUCCESS);
	s32 lockId = *(s32*)status;
	CHECK_EQUAL(lockId, 1);

	// Second lock fails with NCD_ERR_LOCKED
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_LOCKWIRELESS, 0, 1, lockVec), IPC_SUCCESS);
	CHECK_EQUAL(*(s32*)status, NCD_ERR_LOCKED);

	// Wrong unlock ID fails with NCD_ERR_INVALID
	u32 wrongId = 99;
	IoctlvMessageData unlockVec[2] = {
		{ &wrongId, sizeof(wrongId) },
		{ status, sizeof(status) },
	};
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_UNLOCKWIRELESS, 1, 1, unlockVec), IPC_SUCCESS);
	CHECK_EQUAL(*(s32*)status, NCD_ERR_INVALID);

	// Correct unlock ID succeeds, allowing subsequent lock (lockId == 2)
	u32 goodId = (u32)lockId;
	unlockVec[0].Data = &goodId;
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_UNLOCKWIRELESS, 1, 1, unlockVec), IPC_SUCCESS);
	CHECK_EQUAL(*(s32*)status, NCD_SUCCESS);

	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_LOCKWIRELESS, 0, 1, lockVec), IPC_SUCCESS);
	CHECK_EQUAL(*(s32*)status, 2);
}

static void TestConfigReadWriteAndLinkStatus(void)
{
	ResetEnv(true);
	static u8 cfgBuf[NCD_CONFIG_SIZE] ALIGNED(32);
	u8 status[NCD_STATUS_BUFFER_SIZE] ALIGNED(32);

	// ReadConfig with [config, status] order
	memset(cfgBuf, 0, sizeof(cfgBuf));
	IoctlvMessageData readVecA[2] = {
		{ cfgBuf, sizeof(cfgBuf) },
		{ status, sizeof(status) },
	};
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_READCONFIG, 0, 2, readVecA), IPC_SUCCESS);
	CHECK_EQUAL(*(s32*)status, NCD_SUCCESS);
	CHECK_BYTES(cfgBuf, MockNandConfig, NCD_CONFIG_SIZE);

	// GetIfConfig with [status, config] order
	memset(cfgBuf, 0, sizeof(cfgBuf));
	IoctlvMessageData readVecB[2] = {
		{ status, sizeof(status) },
		{ cfgBuf, sizeof(cfgBuf) },
	};
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_GETIFCONFIG, 0, 2, readVecB), IPC_SUCCESS);
	CHECK_EQUAL(*(s32*)status, NCD_SUCCESS);
	CHECK_BYTES(cfgBuf, MockNandConfig, NCD_CONFIG_SIZE);

	// SetIpConfig updates RAM only (does not touch NAND)
	cfgBuf[0] = 0xDE;
	cfgBuf[1] = 0xAD;
	IoctlvMessageData writeVec[2] = {
		{ cfgBuf, sizeof(cfgBuf) },
		{ status, sizeof(status) },
	};
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_SETIPCONFIG, 1, 1, writeVec), IPC_SUCCESS);
	CHECK_EQUAL(*(s32*)status, NCD_SUCCESS);
	CHECK_EQUAL(MockNandWriteCount, 0U);
	CHECK_EQUAL(State.ConfigData[0], 0xDE);

	// WriteConfig persists to NAND
	cfgBuf[0] = 0xCA;
	cfgBuf[1] = 0xFE;
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_WRITECONFIG, 1, 1, writeVec), IPC_SUCCESS);
	CHECK_EQUAL(*(s32*)status, NCD_SUCCESS);
	CHECK_EQUAL(MockNandWriteCount, 1U);
	CHECK_EQUAL(MockNandConfig[0], 0xCA);
	CHECK_EQUAL(MockNandConfig[1], 0xFE);

	// LinkStatus query
	State.LinkStatus = NCD_LINK_WIRELESS;
	IoctlvMessageData linkVec[1] = { { status, sizeof(status) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_NCD_GETLINKSTATUS, 0, 1, linkVec), IPC_SUCCESS);
	CHECK_EQUAL(*(u32*)status, NCD_LINK_WIRELESS);

	// Invalid ioctl rejected
	CHECK_EQUAL(SendIoctlv(0x99, 0, 0, NULL), IPC_EINVAL);
}

int main(void)
{
	TestOpenCloseAndMac();
	TestWirelessLockUnlock();
	TestConfigReadWriteAndLinkStatus();
	return TestFinish("ncd");
}
