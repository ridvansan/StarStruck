/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	di_test - unit tests for the DI module (/dev/di) with a mock optical drive

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/di.h>
#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/ipc.h>
#include <ios/syscalls.h>
#include <string.h>

#include "runtime/test.h"

u32 DiMockRegs[0x10] ALIGNED(32);

#include "di.h"

// ---- Mock DI hardware & IOS syscalls ----

static u8 MockDisc[0x4000] ALIGNED(32);
static u8 MockInquiry[0x20] ALIGNED(32);
static bool MockResetAsserted;
static u32 MockResetCount;
static bool MockSpinupEnabled;
static bool MockDvdReadDisabled;
static bool MockForceDriveError;
static u32 MockDriveErrorCode;
static u32 MockLastImmCmd;

static s32 LastReplyResult;
static IpcMessage* LastReplyMessage;
static u32 ReplyCount;
static s32 NextQueueId;
static s32 RegisteredDiIrqQueue;

static u32 ReadReg(u32 off)
{
	return DiMockRegs[off / sizeof(u32)];
}

static void WriteReg(u32 off, u32 val)
{
	DiMockRegs[off / sizeof(u32)] = val;
}

static void SimulateDriveHardware(void);

// Emulate real Hollywood DI register write semantics (W1C interrupt flags on DISR/DICVR)
void DiMockWrite32(u32 reg, u32 val)
{
	u32 off = reg - DI_HW_BASE;
	if (off == 0x00)
	{
		// DISR: BRKINT/TCINT/DEINT are write-1-to-clear; mask bits & BRK are writable
		u32 cur = ReadReg(0x00);
		u32 w1c = val & (DISR_BRKINT | DISR_TCINT | DISR_DEINT);
		u32 masks = val & (DISR_BRKINTMASK | DISR_TCINTMASK | DISR_DEINTMASK | DISR_BRK);
		WriteReg(0x00, (cur & ~w1c & (DISR_BRKINT | DISR_TCINT | DISR_DEINT)) | masks);
		return;
	}
	if (off == 0x04)
	{
		// DICVR: CVRINT is W1C, CVRINTMASK is writable, CVR is hardware read-only
		u32 cur = ReadReg(0x04);
		u32 next = (cur & DICVR_CVR) | (val & DICVR_CVRINTMASK);
		if ((cur & DICVR_CVRINT) && !(val & DICVR_CVRINT))
			next |= DICVR_CVRINT;
		WriteReg(0x04, next);
		return;
	}

	WriteReg(off, val);
}

// Simulate the optical drive executing the command programmed into DI_REG_CMDBUF0..2 / DIMAR / DILENGTH / DICR
static void SimulateDriveHardware(void)
{
	u32 cr = ReadReg(0x1C);
	if ((cr & DICR_TSTART) == 0)
		return;

	// Clear TSTART as hardware finishes transfer
	WriteReg(0x1C, cr & ~DICR_TSTART);

	if (MockForceDriveError)
	{
		WriteReg(0x00, ReadReg(0x00) | DISR_DEINT);
		return;
	}

	u32 cmd0 = ReadReg(0x08);
	u32 cmd1 = ReadReg(0x0C);
	u32 cmd2 = ReadReg(0x10);
	u32 mar = ReadReg(0x14);
	u32 len = ReadReg(0x18);

	if (cr & DICR_DMA)
	{
		u8* dst = (u8*)mar;
		if (cmd0 == DI_CMD_INQUIRY)
		{
			memcpy(dst, MockInquiry, len < sizeof(MockInquiry) ? len : sizeof(MockInquiry));
		}
		else if (cmd0 == DI_CMD_READ_DISKID)
		{
			memcpy(dst, MockDisc, len < sizeof(MockDisc) ? len : sizeof(MockDisc));
		}
		else if (cmd0 == DI_CMD_READ)
		{
			u32 byteOff = cmd1 << 2;
			if (byteOff + len <= sizeof(MockDisc))
				memcpy(dst, MockDisc + byteOff, len);
			else
				memset(dst, 0xEE, len);
		}
		WriteReg(0x18, 0);
	}
	else
	{
		MockLastImmCmd = cmd0;
		if (cmd0 == DI_CMD_REQ_ERROR)
			WriteReg(0x20, MockDriveErrorCode);
		else
			WriteReg(0x20, 0);
	}

	(void)cmd2;
	WriteReg(0x00, ReadReg(0x00) | DISR_TCINT);
}

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSReceiveMessage(s32 queueid UNUSED, void* message, MessageQueueFlags flags UNUSED)
{
	SimulateDriveHardware();
	if (message != NULL)
		*(void**)message = DI_MSG_IRQ;
	return IPC_SUCCESS;
}

s32 OSRegisterResourceManager(const char* devicePath UNUSED, const s32 queueid UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSRegisterEventHandler(u8 device, s32 queueid, void* message UNUSED)
{
	if (device == IRQ_DI)
		RegisteredDiIrqQueue = queueid;
	return IPC_SUCCESS;
}

s32 OSClearAndEnableDIInterrupt(void)
{
	SimulateDriveHardware();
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

void OSDCInvalidateRange(const void* start UNUSED, u32 size UNUSED)
{
}

void OSAhbFlushFrom(AHBDEV type UNUSED)
{
}

void OSAhbFlushTo(AHBDEV type UNUSED)
{
}

u32 OSVirtualToPhysical(u32 virtualAddress)
{
	return virtualAddress;
}

s32 OSAssertDiReset(void)
{
	MockResetAsserted = true;
	MockResetCount++;
	return IPC_SUCCESS;
}

s32 OSDeassertDiReset(void)
{
	MockResetAsserted = false;
	return IPC_SUCCESS;
}

bool OSIsDiResetAsserted(void)
{
	return MockResetAsserted;
}

s32 OSSetDiSpinup(bool isEnabled)
{
	MockSpinupEnabled = isEnabled;
	return IPC_SUCCESS;
}

s32 OSSetDvdReadDisable(bool isDisabled)
{
	MockDvdReadDisabled = isDisabled;
	return IPC_SUCCESS;
}

bool OSGetDvdReadDisable(void)
{
	return MockDvdReadDisabled;
}

s32 OSIOSCDeleteObject(u32 keyHandle UNUSED)
{
	return IPC_SUCCESS;
}

// ---- Test helpers ----

static DiState State;
static void* QueueBuf[16];
static void* IrqQueueBuf[8];

static void ResetEnv(void)
{
	memset(DiMockRegs, 0, sizeof(DiMockRegs));
	memset(MockDisc, 0, sizeof(MockDisc));
	memset(MockInquiry, 0, sizeof(MockInquiry));

	// Populate recognizable inquiry & disc data
	// Inquiry: revision 0x20080714 at +0x04
	MockInquiry[4] = 0x20;
	MockInquiry[5] = 0x08;
	MockInquiry[6] = 0x07;
	MockInquiry[7] = 0x14;
	// Disc ID: "RMGE01" (Super Mario Galaxy) + Wii magic 0x5D1C9EA3 at +0x18
	memcpy(MockDisc, "RMGE01", 6);
	MockDisc[0x18] = 0x5D;
	MockDisc[0x19] = 0x1C;
	MockDisc[0x1A] = 0x9E;
	MockDisc[0x1B] = 0xA3;

	// Mock partition at offset 0x1000: header at 0x1000 + 0x2A0 has dataOffset=0x400 (words: 0x100) at [5], dataSize=0x800 (words: 0x200) at [6]
	u32* partHdr = (u32*)(MockDisc + 0x12A0);
	partHdr[5] = 0x00000100U; // +0x400 bytes from partition start -> 0x1400
	partHdr[6] = 0x00000200U; // 0x800 bytes size
	for (u32 i = 0; i < 0x100; i++)
		MockDisc[0x1400 + i] = (u8)(i ^ 0xA5);

	MockResetAsserted = true;
	MockResetCount = 0;
	MockSpinupEnabled = false;
	MockDvdReadDisabled = true;
	MockForceDriveError = false;
	MockDriveErrorCode = 0x052400;
	MockLastImmCmd = 0;

	LastReplyResult = 0;
	LastReplyMessage = NULL;
	ReplyCount = 0;
	NextQueueId = 0;
	RegisteredDiIrqQueue = -1;

	CHECK_EQUAL(DiInit(&State, QueueBuf, 16, IrqQueueBuf, 8), IPC_SUCCESS);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	u32 before = ReplyCount;
	DiProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

static s32 SendDiIoctl(u32 ioctl, u32 a1, u32 a2, void* outBuf, u32 outLen)
{
	u32 inBuf[8] ALIGNED(32);
	memset(inBuf, 0, sizeof(inBuf));
	inBuf[0] = ioctl << 24;
	inBuf[1] = a1;
	inBuf[2] = a2;

	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTL;
	msg.Request.FileDescriptor = DI_FD_HANDLE;
	msg.Request.Message.Ioctl.Ioctl = ioctl;
	msg.Request.Message.Ioctl.InputBuffer = inBuf;
	msg.Request.Message.Ioctl.InputLength = sizeof(inBuf);
	msg.Request.Message.Ioctl.IoBuffer = outBuf;
	msg.Request.Message.Ioctl.IoLength = outLen;

	u32 before = ReplyCount;
	DiProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

// ---- Test cases ----

static void TestInitOpenAndInquiry(void)
{
	ResetEnv();
	CHECK(!MockResetAsserted);
	CHECK(MockSpinupEnabled);
	CHECK_EQUAL(RegisteredDiIrqQueue, State.IrqQueueId);

	CHECK_EQUAL(SendOpen(DI_DEVICE_PATH), DI_FD_HANDLE);
	CHECK_EQUAL(SendOpen("/dev/di/bad"), IPC_ENOENT);

	u8 inquiryOut[0x20] ALIGNED(32);
	memset(inquiryOut, 0, sizeof(inquiryOut));
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_INQUIRY, 0, 0, inquiryOut, sizeof(inquiryOut)), DI_RESULT_OK);
	CHECK_BYTES(inquiryOut, MockInquiry, sizeof(MockInquiry));

	u8 idOut[0x20] ALIGNED(32);
	memset(idOut, 0, sizeof(idOut));
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READDISKID, 0, 0, idOut, sizeof(idOut)), DI_RESULT_OK);
	CHECK_BYTES(idOut, MockDisc, 0x20);
}

static void TestUnencryptedReadAndSecurity(void)
{
	ResetEnv();
	u8 buf[0x40] ALIGNED(32);
	memset(buf, 0, sizeof(buf));

	// Allowed header read (< 0x50000)
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0, buf, sizeof(buf)), DI_RESULT_OK);
	CHECK_BYTES(buf, MockDisc, 0x20);

	// Out-of-bounds unencrypted read rejected when DVD read is disabled
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0x50000 >> 2, buf, sizeof(buf)), DI_RESULT_SECURITY);

	// Enabling DVD video clears DIFLAGS_NO_DVD and allows raw reads
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_ENABLEDVDVIDEO, 1, 0, NULL, 0), IPC_SUCCESS);
	CHECK(!MockDvdReadDisabled);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0x1400 >> 2, buf, sizeof(buf)), DI_RESULT_OK);
	CHECK_BYTES(buf, MockDisc + 0x1400, 0x20);

	// Disabling DVD video re-enables DIFLAGS_NO_DVD
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_ENABLEDVDVIDEO, 0, 0, NULL, 0), IPC_SUCCESS);
	CHECK(MockDvdReadDisabled);
}

static void TestPartitionOpenReadClose(void)
{
	ResetEnv();
	u8 buf[0x40] ALIGNED(32);
	memset(buf, 0, sizeof(buf));

	// Reading without open partition fails with security error
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, buf, sizeof(buf)), DI_RESULT_SECURITY);

	// Open partition at offset 0x1000 (words: 0x400)
	u32 cmd[8] ALIGNED(32);
	memset(cmd, 0, sizeof(cmd));
	cmd[0] = IOCTL_DI_OPENPARTITION << 24;
	cmd[1] = 0x1000 >> 2;
	u32 errOut[8] ALIGNED(32);
	memset(errOut, 0xFF, sizeof(errOut));

	IoctlvMessageData vecs[5];
	memset(vecs, 0, sizeof(vecs));
	vecs[0].Data = cmd;
	vecs[0].Length = sizeof(cmd);
	vecs[4].Data = errOut;
	vecs[4].Length = sizeof(errOut);

	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = DI_FD_HANDLE;
	msg.Request.Message.Ioctlv.Ioctl = IOCTL_DI_OPENPARTITION;
	msg.Request.Message.Ioctlv.InputArgc = 3;
	msg.Request.Message.Ioctlv.IoArgc = 2;
	msg.Request.Message.Ioctlv.MessageData = vecs;

	DiProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, DI_RESULT_OK);
	CHECK_EQUAL(errOut[0], 0);
	CHECK(State.PartitionOpen);

	// Read 0x40 bytes from offset 0 inside partition -> MockDisc + 0x1400
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, buf, sizeof(buf)), DI_RESULT_OK);
	CHECK_BYTES(buf, MockDisc + 0x1400, 0x40);

	// Close partition -> subsequent reads fail again
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_CLOSEPARTITION, 0, 0, NULL, 0), DI_RESULT_OK);
	CHECK(!State.PartitionOpen);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, buf, sizeof(buf)), DI_RESULT_SECURITY);
}

static void TestCoverInterruptResetAndErrors(void)
{
	ResetEnv();
	u32 out[8] ALIGNED(32);
	memset(out, 0, sizeof(out));

	// Cover closed -> status = 2
	WriteReg(0x04, 0);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_GETCOVERSTATUS, 0, 0, out, sizeof(out)), DI_RESULT_OK);
	CHECK_EQUAL(out[0], DI_COVER_STATUS_CLOSED);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_WAITFORCOVERCLOSE, 0, 0, NULL, 0), DI_RESULT_COVER_CLOSED);

	// Cover open -> status = 1 and WaitForCoverClose blocks asynchronously
	WriteReg(0x04, DICVR_CVR);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_GETCOVERSTATUS, 0, 0, out, sizeof(out)), DI_RESULT_OK);
	CHECK_EQUAL(out[0], DI_COVER_STATUS_OPEN);

	u32 inBuf[8] ALIGNED(32);
	memset(inBuf, 0, sizeof(inBuf));
	inBuf[0] = IOCTL_DI_WAITFORCOVERCLOSE << 24;
	IpcMessage waitMsg;
	memset(&waitMsg, 0, sizeof(waitMsg));
	waitMsg.Request.Command = IOS_IOCTL;
	waitMsg.Request.FileDescriptor = DI_FD_HANDLE;
	waitMsg.Request.Message.Ioctl.Ioctl = IOCTL_DI_WAITFORCOVERCLOSE;
	waitMsg.Request.Message.Ioctl.InputBuffer = inBuf;
	waitMsg.Request.Message.Ioctl.InputLength = sizeof(inBuf);

	u32 repliesBefore = ReplyCount;
	DiProcessMessage(&State, &waitMsg);
	CHECK_EQUAL(ReplyCount, repliesBefore); // Pending
	CHECK_EQUAL(RegisteredDiIrqQueue, State.QueueId);

	// Close cover and deliver DI_MSG_IRQ -> wait completes with DI_RESULT_COVER_CLOSED (4)
	WriteReg(0x04, DICVR_CVRINT | DICVR_CVRINTMASK);
	DiProcessMessage(&State, DI_MSG_IRQ);
	CHECK_EQUAL(ReplyCount, repliesBefore + 1);
	CHECK(LastReplyMessage == &waitMsg);
	CHECK_EQUAL(LastReplyResult, DI_RESULT_COVER_CLOSED);
	CHECK_EQUAL(RegisteredDiIrqQueue, State.IrqQueueId);

	// Reset with spinup=0
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_RESET, 0, 0, NULL, 0), DI_RESULT_OK);
	CHECK(!MockSpinupEnabled);
	CHECK_EQUAL(MockResetCount, 1);

	// RequestError reads DIIMMBUF
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_REQUESTERROR, 0, 0, out, sizeof(out)), DI_RESULT_OK);
	CHECK_EQUAL(out[0], MockDriveErrorCode);

	// StopMotor & AudioBufferConfig
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_STOPMOTOR, 1, 0, NULL, 0), DI_RESULT_OK);
	CHECK_EQUAL(MockLastImmCmd, DI_CMD_STOP_MOTOR | (1U << 17));
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_AUDIOBUFFERCONFIG, 1, 10, NULL, 0), DI_RESULT_OK);
	CHECK_EQUAL(MockLastImmCmd, DI_CMD_AUDIO_CFG | (1U << 16) | 10U);

	// Drive error interrupt -> DI_RESULT_DRIVE_ERROR (2)
	MockForceDriveError = true;
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_INQUIRY, 0, 0, out, sizeof(out)), DI_RESULT_DRIVE_ERROR);
}

int main(void)
{
	TestInitOpenAndInquiry();
	TestUnencryptedReadAndSecurity();
	TestPartitionOpenReadClose();
	TestCoverInterruptResetAndErrors();
	return TestFinish("di");
}
