/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	stm_test - unit tests for the STM module (/dev/stm/immediate & /dev/stm/eventhook)

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/ipc.h>
#include <ios/stm.h>
#include <ios/syscalls.h>
#include <string.h>

#include "runtime/test.h"

// Fake Hollywood register block in RAM (offsets 0x000..0x1FF), referenced by hardware.c under STM_TEST_BUILD
u32 StmMockHwRegs[0x80] ALIGNED(32);

#include "stm.h"

// ---- Mock IOS kernel state ----

static s32 LastReplyResult;
static IpcMessage* LastReplyMessage;
static u32 ReplyCount;
static u32 RegisteredManagers;
static char RegisteredPaths[4][32];
static u32 RegisteredIrqMask;
static u32 EnabledIrqCount[32];
static bool TimerRunning;
static u32 TimerPeriodUs;
static u32 FlushCount;

static u32 ReadReg(u32 offset)
{
	return StmMockHwRegs[offset / sizeof(u32)];
}

static void WriteReg(u32 offset, u32 value)
{
	StmMockHwRegs[offset / sizeof(u32)] = value;
}

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return 1;
}

s32 OSCreateTimer(u32 delayUs UNUSED, u32 periodUs UNUSED, const s32 queueid UNUSED, void* message UNUSED)
{
	return 7;
}

s32 OSRestartTimer(s32 timerId UNUSED, u32 timeUs UNUSED, u32 repeatTimeUs)
{
	// The kernel ignores this while the timer is running
	if (TimerRunning)
		return IPC_SUCCESS;

	TimerRunning = true;
	TimerPeriodUs = repeatTimeUs;
	return IPC_SUCCESS;
}

s32 OSStopTimer(s32 timerId UNUSED)
{
	TimerRunning = false;
	TimerPeriodUs = 0;
	return IPC_SUCCESS;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	if (RegisteredManagers < 4)
		strncpy(RegisteredPaths[RegisteredManagers], devicePath, 31);
	RegisteredManagers++;
	return IPC_SUCCESS;
}

s32 OSRegisterEventHandler(u8 device, s32 queueid UNUSED, void* message UNUSED)
{
	if (device < 32)
		RegisteredIrqMask |= (1U << device);
	return IPC_SUCCESS;
}

s32 OSClearAndEnableEvent(u32 event)
{
	if (event < 32)
		EnabledIrqCount[event]++;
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
	FlushCount++;
}

// ---- Test helpers ----

static StmState State;
static void* QueueBuf[16];

static void ResetEnv(void)
{
	memset(StmMockHwRegs, 0, sizeof(StmMockHwRegs));
	// Typical booted Wii defaults: fan + DCDC on, RSTBINB high (not in reset)
	WriteReg(0x0E0, STM_GP_FAN | STM_GP_DCDC);
	WriteReg(0x0C0, STM_GP_SENSORBAR);
	WriteReg(0x194, STM_RSTBINB);

	LastReplyResult = 0;
	LastReplyMessage = NULL;
	ReplyCount = 0;
	RegisteredManagers = 0;
	memset(RegisteredPaths, 0, sizeof(RegisteredPaths));
	RegisteredIrqMask = 0;
	memset(EnabledIrqCount, 0, sizeof(EnabledIrqCount));
	TimerRunning = false;
	TimerPeriodUs = 0;
	FlushCount = 0;

	CHECK_EQUAL(StmInit(&State, QueueBuf, 16), IPC_SUCCESS);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	u32 before = ReplyCount;
	StmProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

static s32 SendClose(s32 fd)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_CLOSE;
	msg.Request.FileDescriptor = fd;
	u32 before = ReplyCount;
	StmProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

static s32 SendIoctlSync(s32 fd, u32 ioctl, void* inBuf, u32 inLen, void* outBuf, u32 outLen)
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
	StmProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

// ---- Test cases ----

static void TestInitAndOpenClose(void)
{
	ResetEnv();
	CHECK_EQUAL(RegisteredManagers, 2);
	CHECK(strcmp(RegisteredPaths[0], STM_IMMEDIATE_PATH) == 0);
	CHECK(strcmp(RegisteredPaths[1], STM_EVENTHOOK_PATH) == 0);
	CHECK((RegisteredIrqMask & (1U << IRQ_GPIO1)) != 0);
	CHECK((RegisteredIrqMask & (1U << IRQ_RESET)) != 0);
	CHECK_EQUAL(EnabledIrqCount[IRQ_GPIO1], 1);
	CHECK_EQUAL(EnabledIrqCount[IRQ_RESET], 1);
	CHECK((ReadReg(0x0DC) & STM_GP_SLOTLED) != 0);
	CHECK((ReadReg(0x0C4) & STM_GP_SLOTLED) != 0);

	CHECK_EQUAL(SendOpen(STM_IMMEDIATE_PATH), STM_FD_IMMEDIATE);
	CHECK_EQUAL(SendOpen(STM_EVENTHOOK_PATH), STM_FD_EVENTHOOK);
	CHECK_EQUAL(SendOpen("/dev/stm/unknown"), IPC_ENOENT);
	CHECK_EQUAL(SendClose(STM_FD_IMMEDIATE), IPC_SUCCESS);
	CHECK_EQUAL(SendClose(STM_FD_EVENTHOOK), IPC_SUCCESS);
	CHECK_EQUAL(SendClose(99), IPC_EINVAL);
}

static void TestEventHookAndButtons(void)
{
	ResetEnv();

	// Releasing with no active hook returns STM_ENOHANDLER
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_RELEASE_EH, NULL, 0, NULL, 0), STM_ENOHANDLER);

	// Register async eventhook
	u32 eventOut = 0;
	IpcMessage hookMsg;
	memset(&hookMsg, 0, sizeof(hookMsg));
	hookMsg.Request.Command = IOS_IOCTL;
	hookMsg.Request.FileDescriptor = STM_FD_EVENTHOOK;
	hookMsg.Request.Message.Ioctl.Ioctl = IOCTL_STM_EVENTHOOK;
	hookMsg.Request.Message.Ioctl.IoBuffer = &eventOut;
	hookMsg.Request.Message.Ioctl.IoLength = sizeof(eventOut);

	u32 repliesBefore = ReplyCount;
	StmProcessMessage(&State, &hookMsg);
	CHECK_EQUAL(ReplyCount, repliesBefore); // Must remain pending!

	// Duplicate registration fails with IPC_EEXIST
	CHECK_EQUAL(SendIoctlSync(STM_FD_EVENTHOOK, IOCTL_STM_EVENTHOOK, NULL, 0, &eventOut, sizeof(eventOut)), IPC_EEXIST);

	// Simulate physical Power button IRQ
	StmProcessMessage(&State, STM_MSG_IRQ_POWER);
	CHECK(LastReplyMessage == &hookMsg);
	CHECK_EQUAL(LastReplyResult, IPC_SUCCESS);
	CHECK_EQUAL(eventOut, STM_EVENT_POWER);
	CHECK_EQUAL(EnabledIrqCount[IRQ_GPIO1], 2);

	// Re-register and simulate physical Reset button IRQ
	eventOut = 0;
	StmProcessMessage(&State, &hookMsg);
	StmProcessMessage(&State, STM_MSG_IRQ_RESET);
	CHECK_EQUAL(LastReplyResult, IPC_SUCCESS);
	CHECK_EQUAL(eventOut, STM_EVENT_RESET);
	CHECK_EQUAL(EnabledIrqCount[IRQ_RESET], 2);

	// Re-register and release via IOCTL_STM_RELEASE_EH
	eventOut = 0xDEADBEEF;
	StmProcessMessage(&State, &hookMsg);
	u32 beforeRelease = ReplyCount;
	IpcMessage relMsg;
	memset(&relMsg, 0, sizeof(relMsg));
	relMsg.Request.Command = IOS_IOCTL;
	relMsg.Request.FileDescriptor = STM_FD_IMMEDIATE;
	relMsg.Request.Message.Ioctl.Ioctl = IOCTL_STM_RELEASE_EH;
	StmProcessMessage(&State, &relMsg);
	CHECK_EQUAL(ReplyCount, beforeRelease + 2); // Both eventhook and release replied
	CHECK_EQUAL(LastReplyResult, IPC_SUCCESS);
	CHECK_EQUAL(eventOut, 0);
}

static void TestLedModeAndFlash(void)
{
	ResetEnv();

	// Bright mode turns slot LED solidly ON and stops timer
	u32 mode = STM_LED_BRIGHT;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDMODE, &mode, 4, NULL, 0), IPC_SUCCESS);
	CHECK((ReadReg(0x0C0) & STM_GP_SLOTLED) != 0);
	CHECK(!TimerRunning);

	// Off mode turns slot LED OFF
	mode = STM_LED_OFF;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDMODE, &mode, 4, NULL, 0), IPC_SUCCESS);
	CHECK((ReadReg(0x0C0) & STM_GP_SLOTLED) == 0);
	CHECK(!TimerRunning);

	// Dim mode starts PWM timer and pulses LED every 8 ticks
	mode = STM_LED_DIM;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDMODE, &mode, 4, NULL, 0), IPC_SUCCESS);
	CHECK(TimerRunning);
	CHECK_EQUAL(TimerPeriodUs, STM_LED_PWM_TICK_US);
	StmProcessMessage(&State, STM_MSG_LED_TIMER); // tick 1 -> off
	CHECK((ReadReg(0x0C0) & STM_GP_SLOTLED) == 0);
	for (int i = 0; i < 7; i++)
		StmProcessMessage(&State, STM_MSG_LED_TIMER); // tick 8 -> on
	CHECK((ReadReg(0x0C0) & STM_GP_SLOTLED) != 0);

	// Invalid LED mode rejected
	mode = 3;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDMODE, &mode, 4, NULL, 0), STM_EINVAL);

	// LED flash starts flash timer and toggles every tick
	u32 flash = 1;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDFLASH, &flash, 4, NULL, 0), IPC_SUCCESS);
	CHECK(TimerRunning);
	CHECK_EQUAL(TimerPeriodUs, STM_LED_FLASH_PERIOD_US);
	CHECK((ReadReg(0x0C0) & STM_GP_SLOTLED) != 0);
	StmProcessMessage(&State, STM_MSG_LED_TIMER);
	CHECK((ReadReg(0x0C0) & STM_GP_SLOTLED) == 0);
	StmProcessMessage(&State, STM_MSG_LED_TIMER);
	CHECK((ReadReg(0x0C0) & STM_GP_SLOTLED) != 0);

	// Stop flash with LED mode OFF
	mode = STM_LED_OFF;
	SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDMODE, &mode, 4, NULL, 0);
	flash = 0;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDFLASH, &flash, 4, NULL, 0), IPC_SUCCESS);
	CHECK(!TimerRunning);
	CHECK((ReadReg(0x0C0) & STM_GP_SLOTLED) == 0);
}

// Changing between the two timed modes has to change the period of the timer as well
static void TestLedTimerPeriodFollowsMode(void)
{
	ResetEnv();

	u32 mode = STM_LED_DIM;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDMODE, &mode, 4, NULL, 0), IPC_SUCCESS);
	CHECK_EQUAL(TimerPeriodUs, STM_LED_PWM_TICK_US);

	u32 flash = 1;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDFLASH, &flash, 4, NULL, 0), IPC_SUCCESS);
	CHECK_EQUAL(TimerPeriodUs, STM_LED_FLASH_PERIOD_US);

	flash = 0;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_LEDFLASH, &flash, 4, NULL, 0), IPC_SUCCESS);
	CHECK(TimerRunning);
	CHECK_EQUAL(TimerPeriodUs, STM_LED_PWM_TICK_US);
}

static void TestViDimming(void)
{
	ResetEnv();
	WriteReg(0x01C, 0x11223344U);
	WriteReg(0x020, 0x55667788U);
	WriteReg(0x024, 0x12345678U);
	WriteReg(0x028, 0x99AABBCCU);

	// Changes 8 bits of HW_VIDIM and all bits of the last register, keeps the one in between
	u32 buffer[8] ALIGNED(32) = { 0xFFFFFFBFU, 0, 0x01020304U, 0, 0xFFFFFF00U, 0xFFFFFFFFU, 0, 0 };
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_VIDIMMING, buffer, 0x20, buffer, 0x20), IPC_SUCCESS);
	CHECK_EQUAL(ReadReg(0x01C), 0x112233BFU);
	CHECK_EQUAL(ReadReg(0x020), 0x55667788U);
	CHECK_EQUAL(ReadReg(0x028), 0x01020304U);
	CHECK_EQUAL(ReadReg(0x024), 0x12345678U); // HW_VISOLID is something else
	CHECK_EQUAL(buffer[0], 0x11223344U);
	CHECK_EQUAL(buffer[1], 0x55667788U);
	CHECK_EQUAL(buffer[2], 0x99AABBCCU);
	CHECK_EQUAL(buffer[3], 5);
	CHECK_EQUAL(FlushCount, 1);

	// The buffers have to be big enough
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_VIDIMMING, buffer, 0x18, buffer, 0x20), STM_EINVAL);
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_VIDIMMING, buffer, 0x20, buffer, 0x1C), STM_EINVAL);
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_VIDIMMING, NULL, 0x20, buffer, 0x20), STM_EINVAL);
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_VIDIMMING, buffer, 0x20, NULL, 0x20), STM_EINVAL);
}

static s32 IsIdle(void)
{
	u32 idle = 99;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_GET_IDLEMODE, NULL, 0, &idle, 4), IPC_SUCCESS);
	return (s32)idle;
}

static void TestIdleModeAndWakeup(void)
{
	ResetEnv();
	WriteReg(0x194, 0xFFFFFFFFU);
	CHECK_EQUAL(IsIdle(), 0);
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_GET_IDLEMODE, NULL, 0, NULL, 0), STM_EINVAL);

	// The configuration of the system menu turns off everything
	u32 config = 0xFCE082C0U;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_IDLEMODE, &config, 4, NULL, 0), IPC_SUCCESS);
	CHECK_EQUAL(ReadReg(0x194), 0x038F3FCFU); // Both resets of Broadway are active, the one of the system is not
	CHECK_EQUAL(ReadReg(0x024), 0x80802001U);
	CHECK_EQUAL(ReadReg(0x0E0) & (STM_GP_FAN | STM_GP_DCDC | STM_GP_SHUTDOWN), 0);
	CHECK_EQUAL(ReadReg(0x0C0) & (STM_GP_SENSORBAR | STM_GP_SLOTLED), 0);
	CHECK_EQUAL(ReadReg(0x188), 0); // HW_SPARE0 does not belong to STM
	CHECK_EQUAL(IsIdle(), 1);

	// The power button starts the console again, without telling Broadway
	u32 eventOut = 0;
	IpcMessage hookMsg;
	memset(&hookMsg, 0, sizeof(hookMsg));
	hookMsg.Request.Command = IOS_IOCTL;
	hookMsg.Request.FileDescriptor = STM_FD_EVENTHOOK;
	hookMsg.Request.Message.Ioctl.Ioctl = IOCTL_STM_EVENTHOOK;
	hookMsg.Request.Message.Ioctl.IoBuffer = &eventOut;
	hookMsg.Request.Message.Ioctl.IoLength = sizeof(eventOut);
	StmProcessMessage(&State, &hookMsg);
	u32 repliesBefore = ReplyCount;
	StmProcessMessage(&State, STM_MSG_IRQ_POWER);
	CHECK_EQUAL(ReplyCount, repliesBefore);
	CHECK_EQUAL(eventOut, 0);
	CHECK_EQUAL(ReadReg(0x0E0) & (STM_GP_FAN | STM_GP_DCDC), STM_GP_FAN | STM_GP_DCDC);
	CHECK_EQUAL(ReadReg(0x194) & STM_RSTBINB, 0);

	// Only the requested parts are turned off
	ResetEnv();
	config = 0;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_IDLEMODE, &config, 4, NULL, 0), IPC_SUCCESS);
	CHECK_EQUAL(ReadReg(0x194), 0x038F3FCFU);
	CHECK_EQUAL(ReadReg(0x024), 0);
	CHECK_EQUAL(ReadReg(0x0E0), STM_GP_FAN | STM_GP_DCDC);
	config = STM_IDLE_FAN_OFF;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_IDLEMODE, &config, 4, NULL, 0), IPC_SUCCESS);
	CHECK_EQUAL(ReadReg(0x0E0), STM_GP_DCDC);

	// The command does the same as the button
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_WAKEUP, NULL, 0, NULL, 0), IPC_SUCCESS);
	CHECK_EQUAL(ReadReg(0x0E0), STM_GP_FAN | STM_GP_DCDC);
	CHECK_EQUAL(ReadReg(0x194), 0x038F3FCEU);
	CHECK_EQUAL(IsIdle(), 0);
}

static void TestVersionAndPowerTransitions(void)
{
	ResetEnv();

	// Version query
	u32 ver = 0;
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_READVER, NULL, 0, &ver, 4), IPC_SUCCESS);
	CHECK_EQUAL(ver, STM_VERSION);

	// Shutdown asserts GP_SHUTDOWN and disables fan/LED/sensorbar
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_SHUTDOWN, NULL, 0, NULL, 0), IPC_SUCCESS);
	CHECK((ReadReg(0x0E0) & STM_GP_SHUTDOWN) != 0);
	CHECK((ReadReg(0x0E0) & STM_GP_FAN) == 0);

	// Hot reset clears RSTBINB in HW_RESETS
	WriteReg(0x194, STM_RSTBINB | 0x20U);
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, IOCTL_STM_HOTRESET, NULL, 0, NULL, 0), IPC_SUCCESS);
	CHECK_EQUAL(ReadReg(0x194), 0x20U);

	// Unknown ioctl returns STM_EINVAL
	CHECK_EQUAL(SendIoctlSync(STM_FD_IMMEDIATE, 0x9999, NULL, 0, NULL, 0), STM_EINVAL);
}

int main(void)
{
	TestInitAndOpenClose();
	TestEventHookAndButtons();
	TestLedModeAndFlash();
	TestLedTimerPeriodFollowsMode();
	TestViDimming();
	TestIdleModeAndWakeup();
	TestVersionAndPowerTransitions();
	return TestFinish("stm");
}
