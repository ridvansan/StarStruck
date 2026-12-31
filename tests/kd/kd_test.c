/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	kd_test - unit tests for KD (/dev/net/kd/request & /dev/net/kd/time)

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/kd.h>
#include <ios/keyring.h>
#include <ios/syscalls.h>
#include <string.h>

#include "kd.h"
#include "runtime/test.h"

// ---- Mock IOS syscalls ----

static u32 MockTimerTicks;
static u32 MockTimerPeriod;
static u32 MockNgId;
static u32 RegisteredDevices;
static s32 LastReplyResult;
static u32 ReplyCount;
static s32 NextQueueId;

u32 OSGetTimerValue(void)
{
	return MockTimerTicks;
}

s32 OSCreateTimer(u32 delayUs, u32 periodUs, const s32 queueid, void* message)
{
	CHECK_EQUAL(delayUs, periodUs);
	CHECK_EQUAL(queueid, 1);
	CHECK(message == KD_MSG_CLOCK);
	MockTimerPeriod = periodUs;
	return 3;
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

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, KD_REQUEST_PATH) == 0 || strcmp(devicePath, KD_TIME_PATH) == 0);
	RegisteredDevices++;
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

// ---- Helpers ----

static KdState State;
static void* QueueBuf[16];

static void ResetEnv(void)
{
	MockTimerTicks = 1000000U;
	MockNgId = 0x12345678U;
	RegisteredDevices = 0;
	LastReplyResult = 0;
	ReplyCount = 0;
	NextQueueId = 0;

	CHECK_EQUAL(KdInit(&State, QueueBuf, 16), IPC_SUCCESS);
	CHECK_EQUAL(RegisteredDevices, 2U);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	u32 before = ReplyCount;
	KdProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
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

	u32 before = ReplyCount;
	KdProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

// ---- Tests ----

static void TestOpenClose(void)
{
	ResetEnv();
	CHECK_EQUAL(SendOpen(KD_REQUEST_PATH), KD_FD_REQUEST);
	CHECK_EQUAL(SendOpen(KD_TIME_PATH), KD_FD_TIME);
	CHECK_EQUAL(SendOpen("/dev/net/kd/unknown"), IPC_ENOENT);
}

static void TestKdTimeLifecycle(void)
{
	ResetEnv();
	u8 outBuf[16] ALIGNED(32);
	u8 inBuf[16] ALIGNED(32);

	// Before initialization, GetUniversalTime returns KD_ERR_NOT_READY (-30)
	memset(outBuf, 0, sizeof(outBuf));
	CHECK_EQUAL(SendIoctl(KD_FD_TIME, IOCTL_KD_GET_UTC_TIME, NULL, 0, outBuf, 12), IPC_SUCCESS);
	s32 retVal = 0;
	memcpy(&retVal, outBuf, sizeof(retVal));
	CHECK_EQUAL(retVal, KD_ERR_NOT_READY);

	// Out-of-range UTC rejected with KD_ERR_INVALID (-3)
	u64 badUtc = 0x10000000ULL;
	u32 bias = 0;
	memcpy(inBuf, &badUtc, sizeof(badUtc));
	memcpy(inBuf + 8, &bias, sizeof(bias));
	CHECK_EQUAL(SendIoctl(KD_FD_TIME, IOCTL_KD_SET_UTC_TIME, inBuf, 12, outBuf, 4), IPC_SUCCESS);
	memcpy(&retVal, outBuf, sizeof(retVal));
	CHECK_EQUAL(retVal, KD_ERR_INVALID);
	CHECK(!State.UtcInitialized);

	// Valid UTC sets baseline and advances with Hollywood timer ticks
	u64 goodUtc = 0x65000000ULL;
	memcpy(inBuf, &goodUtc, sizeof(goodUtc));
	CHECK_EQUAL(SendIoctl(KD_FD_TIME, IOCTL_KD_SET_UTC_TIME, inBuf, 12, outBuf, 4), IPC_SUCCESS);
	memcpy(&retVal, outBuf, sizeof(retVal));
	CHECK_EQUAL(retVal, KD_OK);
	CHECK(State.UtcInitialized);

	// Advance hardware timer by 5 seconds
	MockTimerTicks += 5U * KD_TIMER_TICKS_PER_SEC;
	CHECK_EQUAL(SendIoctl(KD_FD_TIME, IOCTL_KD_GET_UTC_TIME, NULL, 0, outBuf, 12), IPC_SUCCESS);
	u64 readUtc = 0;
	memcpy(&retVal, outBuf, sizeof(retVal));
	memcpy(&readUtc, outBuf + 4, sizeof(readUtc));
	CHECK_EQUAL(retVal, KD_OK);
	CHECK_EQUAL((u32)readUtc, (u32)(goodUtc + 5ULL));

	// SetRtcCounter adjusts UTC by +120s
	u64 delta = 120ULL;
	memcpy(inBuf, &delta, sizeof(delta));
	CHECK_EQUAL(SendIoctl(KD_FD_TIME, IOCTL_KD_SET_RTC_COUNTER, inBuf, 8, outBuf, 4), IPC_SUCCESS);
	CHECK_EQUAL(SendIoctl(KD_FD_TIME, IOCTL_KD_GET_UTC_TIME, NULL, 0, outBuf, 12), IPC_SUCCESS);
	memcpy(&readUtc, outBuf + 4, sizeof(readUtc));
	CHECK_EQUAL((u32)readUtc, (u32)(goodUtc + 125ULL));

	// Undefined ioctl 0x16 returns KD_ERR_UNSUPPORTED (-9)
	CHECK_EQUAL(SendIoctl(KD_FD_TIME, IOCTL_KD_UNDEF_16, NULL, 0, outBuf, 4), KD_ERR_UNSUPPORTED);
}

static u32 GetUtc(void)
{
	u8 outBuf[12] ALIGNED(32);
	u64 utc = 0;

	CHECK_EQUAL(SendIoctl(KD_FD_TIME, IOCTL_KD_GET_UTC_TIME, NULL, 0, outBuf, sizeof(outBuf)), IPC_SUCCESS);
	memcpy(&utc, outBuf + 4, sizeof(utc));
	return (u32)utc;
}

// The timer of the hardware has 32 bits, that is less than 38 minutes
static void TestClockKeepsRunning(void)
{
	ResetEnv();
	u8 outBuf[4] ALIGNED(32);
	u8 inBuf[12] ALIGNED(32) = { 0 };
	const u64 start = 0x65000000ULL;

	MockTimerTicks = 0xFFFFFF00U;
	memcpy(inBuf, &start, sizeof(start));
	CHECK_EQUAL(SendIoctl(KD_FD_TIME, IOCTL_KD_SET_UTC_TIME, inBuf, sizeof(inBuf), outBuf, 4), IPC_SUCCESS);

	// Nobody asks for the time for a day
	const u32 period = MockTimerPeriod / 1000000U;
	CHECK(period != 0 && period < 37U * 60U);
	for (u32 seconds = 0; seconds < 24U * 60U * 60U; seconds += period)
	{
		MockTimerTicks += period * KD_TIMER_TICKS_PER_SEC;
		const u32 replies = ReplyCount;
		KdProcessMessage(&State, KD_MSG_CLOCK);
		CHECK_EQUAL(ReplyCount, replies);
	}
	CHECK_EQUAL(GetUtc(), (u32)start + 24U * 60U * 60U);

	// Parts of a second are not lost when the time is requested often
	for (u32 i = 0; i < 100; i++)
	{
		MockTimerTicks += KD_TIMER_TICKS_PER_SEC / 4U + 1U;
		GetUtc();
	}
	CHECK_EQUAL(GetUtc(), (u32)start + 24U * 60U * 60U + 25U);
}

static void TestKdRequestOperations(void)
{
	ResetEnv();
	u32 outWords[4] ALIGNED(32);
	u32 inWords[4] ALIGNED(32);

	// Scheduler suspend / resume + stat
	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_SUSPEND_SCHEDULER, NULL, 0, outWords, 4), IPC_SUCCESS);
	CHECK_EQUAL((s32)outWords[0], KD_OK);
	CHECK(State.SchedulerSuspended);

	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_GET_SCHEDULER_STAT, NULL, 0, outWords, 16), IPC_SUCCESS);
	CHECK_EQUAL((s32)outWords[0], KD_OK);
	CHECK_EQUAL(outWords[1], 1U);

	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_RESUME_SCHEDULER, NULL, 0, outWords, 4), IPC_SUCCESS);
	CHECK(!State.SchedulerSuspended);

	// Time triggers
	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_GET_TIME_TRIGGERS, NULL, 0, outWords, 12), IPC_SUCCESS);
	CHECK_EQUAL((s32)outWords[0], KD_OK);
	CHECK_EQUAL(outWords[1], 15U);
	CHECK_EQUAL(outWords[2], 30U);

	// Socket startup & cleanup
	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_STARTUP_SOCKET, NULL, 0, outWords, 8), IPC_SUCCESS);
	CHECK(State.SocketStarted);
	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_CLEANUP_SOCKET, NULL, 0, outWords, 8), IPC_SUCCESS);
	CHECK(!State.SocketStarted);

	// RegisterUserId before GenerateUserId returns KD_ERR_NOT_READY
	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_REGISTER_USER_ID, NULL, 0, outWords, 8), IPC_SUCCESS);
	CHECK_EQUAL((s32)outWords[0], KD_ERR_NOT_READY);

	// GenerateUserId derives ID from NG_ID and then RegisterUserId succeeds
	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_GENERATE_USER_ID, NULL, 0, outWords, 16), IPC_SUCCESS);
	CHECK_EQUAL((s32)outWords[0], KD_OK);
	u64 uid = 0;
	memcpy(&uid, &outWords[1], sizeof(uid));
	CHECK_EQUAL((u32)(uid & 0xFFFFFFFFULL), MockNgId);
	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_REGISTER_USER_ID, NULL, 0, outWords, 8), IPC_SUCCESS);
	CHECK_EQUAL((s32)outWords[0], KD_OK);

	// Shutdown event forces scheduler suspend + socket cleanup
	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_STARTUP_SOCKET, NULL, 0, outWords, 8), IPC_SUCCESS);
	inWords[0] = 1U;
	CHECK_EQUAL(SendIoctl(KD_FD_REQUEST, IOCTL_KD_SHUTDOWN_EVENT, inWords, 4, outWords, 4), IPC_SUCCESS);
	CHECK(State.SchedulerSuspended);
	CHECK(!State.SocketStarted);
}

int main(void)
{
	TestOpenClose();
	TestKdTimeLifecycle();
	TestClockKeepsRunning();
	TestKdRequestOperations();
	return TestFinish("kd");
}
