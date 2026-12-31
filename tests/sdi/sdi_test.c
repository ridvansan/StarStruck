/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	sdi_test - unit tests for the SDI module (/dev/sdio/slot0) with a mock SDHCI + SDHC card

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/ipc.h>
#include <ios/sdi.h>
#include <ios/syscalls.h>
#include <string.h>

#include "runtime/test.h"

u32 SdiMockRegs[0x40] ALIGNED(32);

#include "sdi.h"

// ---- Mock SDHCI controller & 16-sector SDHC card ----

#define MOCK_SD_SECTORS    16U
#define MOCK_SD_BLOCK_SIZE 512U
#define MOCK_SD_RCA        0xB368U
#define MOCK_SD_OCR        0xC0FF8000U // Ready (bit 31) + SDHC CCS (bit 30)

static u8 MockCardStorage[MOCK_SD_SECTORS * MOCK_SD_BLOCK_SIZE] ALIGNED(32);
static bool MockAppCmdPending;
static bool MockForceError;
static u32 MockAcmd41Polls;

// What the two interrupt status registers really contain, the register can only clear bits of it
static u32 MockStatus;
static u32 MockCommandCount;
static u32 MockDmaStops;
static bool MockIsStopped;
static u32 MockTransferLeft;
static u8* MockCardData;
static bool MockIsWrite;
static u32 MockUselessWaits;

static s32 LastReplyResult;
static u32 ReplyCount;
static s32 NextQueueId;

static void MockSetPresentState(u32 val)
{
	SdiMockRegs[SDHC_REG_PRESENT_STATE / 4] = val;
}

static void RunCommand(void);

static void SetStatus(u32 bits)
{
	MockStatus |= bits;
	SdiMockRegs[SDHC_REG_NINTR_STATUS / 4] = MockStatus;
}

// Every write reaches the controller as a whole word
void SdiMockOnWrite(u32 reg)
{
	const u32 word = reg & ~3U;

	if (reg == SDHC_REG_SOFTWARE_RESET)
	{
		// Hardware clears software reset bits immediately once reset finishes
		SdiMockRegs[SDHC_REG_CLOCK_CTL / 4] &= ~0xFF000000U;
	}
	else if (word == SDHC_REG_CLOCK_CTL)
	{
		// Hardware asserts INTCLK_STABLE once INTCLK_EN is turned on
		if (SdiMockRegs[SDHC_REG_CLOCK_CTL / 4] & SDHC_CCTL_INTCLK_EN)
			SdiMockRegs[SDHC_REG_CLOCK_CTL / 4] |= SDHC_CCTL_INTCLK_STABLE;
	}
	else if (word == SDHC_REG_NINTR_STATUS)
	{
		// Writing 1 clears a bit, in both halves
		MockStatus &= ~SdiMockRegs[SDHC_REG_NINTR_STATUS / 4];
		SetStatus(0);
	}
	else if (word == SDHC_REG_TRANSFER_MODE)
	{
		RunCommand();
	}
	else if (word == SDHC_REG_DMA_ADDR)
	{
		MockIsStopped = false;
	}
}

// Moves the data up to the next 512 KB boundary, the driver has to write the address to go on from there
static void RunTransfer(void)
{
	u32 address = SdiRead32(SDHC_REG_DMA_ADDR);
	u32 size = 0x80000U - (address & 0x7FFFFU);
	if (size > MockTransferLeft)
		size = MockTransferLeft;

	if (MockIsWrite)
		memcpy(MockCardData, (const void*)address, size);
	else
		memcpy((void*)address, MockCardData, size);

	SdiMockRegs[SDHC_REG_DMA_ADDR / 4] = address + size;
	MockCardData += size;
	MockTransferLeft -= size;
	if (MockTransferLeft != 0)
	{
		MockDmaStops++;
		MockIsStopped = true;
	}
	SetStatus(MockTransferLeft != 0 ? SDHC_NINTR_DMA_INT : SDHC_NINTR_XFER_COMPLETE);
}

static void StartTransfer(u32 sector, bool isWrite)
{
	const u32 offset = sector * MOCK_SD_BLOCK_SIZE;
	const u32 total = (SdiRead16(SDHC_REG_BLOCK_SIZE) & 0x0FFFU) * SdiRead16(SDHC_REG_BLOCK_COUNT);

	CHECK(offset + total <= sizeof(MockCardStorage));
	MockCardData = MockCardStorage + offset;
	MockTransferLeft = total;
	MockIsWrite = isWrite;
}

static void RunCommand(void)
{
	const u16 cmdReg = SdiRead16(SDHC_REG_COMMAND);
	MockCommandCount++;

	// A command that starts before the last one ended is lost
	CHECK_EQUAL(MockTransferLeft, 0);

	// If error injection is enabled, raise error status directly in mock registers
	if (MockForceError)
	{
		SetStatus((0x0001U << 16) | SDHC_NINTR_ERROR);
		return;
	}

	u32 cmdIndex = (cmdReg >> 8) & 0x3FU;
	u32 arg = SdiRead32(SDHC_REG_ARGUMENT);

	u32 r0 = 0, r1 = 0, r2 = 0, r3 = 0;

	if (MockAppCmdPending)
	{
		MockAppCmdPending = false;
		if (cmdIndex == SD_ACMD_SEND_OP_COND)
		{
			MockAcmd41Polls++;
			// Return busy on first poll, ready SDHC on second poll
			r0 = (MockAcmd41Polls >= 2) ? MOCK_SD_OCR : (MOCK_SD_OCR & ~0x80000000U);
		}
		else
		{
			r0 = 0x00000900U;
		}
	}
	else
	{
		switch (cmdIndex)
		{
			case SD_CMD_GO_IDLE_STATE:
				MockAcmd41Polls = 0;
				break;
			case SD_CMD_SEND_IF_COND:
				r0 = arg; // Echo 0x1AA
				break;
			case SD_CMD_APP_CMD:
				MockAppCmdPending = true;
				r0 = 0x00000020U; // APP_CMD bit
				break;
			case SD_CMD_ALL_SEND_CID:
				r0 = 0x11223344U;
				r1 = 0x55667788U;
				r2 = 0x99AABBCCU;
				r3 = 0x00DDEEFFU;
				break;
			case SD_CMD_SEND_RELATIVE_ADDR:
				r0 = ((u32)MOCK_SD_RCA << 16) | 0x0500U;
				break;
			case SD_CMD_READ_SINGLE_BLOCK:
			case SD_CMD_READ_MULTIPLE_BLOCK:
				StartTransfer(arg, false);
				r0 = 0x00000900U;
				break;
			case SD_CMD_WRITE_SINGLE_BLOCK:
			case SD_CMD_WRITE_MULTI_BLOCK:
				StartTransfer(arg, true);
				r0 = 0x00000900U;
				break;
			default:
				r0 = 0x00000900U;
				break;
		}
	}

	SdiMockRegs[SDHC_REG_RESPONSE0 / 4] = r0;
	SdiMockRegs[SDHC_REG_RESPONSE1 / 4] = r1;
	SdiMockRegs[SDHC_REG_RESPONSE2 / 4] = r2;
	SdiMockRegs[SDHC_REG_RESPONSE3 / 4] = r3;

	SetStatus(SDHC_NINTR_CMD_COMPLETE);
}

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

static bool IsInterruptActive(void)
{
	return (MockStatus & SdiRead32(SDHC_REG_NINTR_SIGNAL_EN)) != 0;
}

// The interrupt has to come from the controller, a driver that waits without one never wakes up
s32 OSReceiveMessage(s32 queueid UNUSED, void* message, MessageQueueFlags flags UNUSED)
{
	CHECK(IsInterruptActive());
	if (!IsInterruptActive())
		return IPC_EINVAL;

	if (message != NULL)
		*(void**)message = SDI_MSG_IRQ;
	return IPC_SUCCESS;
}

s32 OSRegisterResourceManager(const char* devicePath UNUSED, const s32 queueid UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSRegisterEventHandler(u8 device UNUSED, s32 queueid UNUSED, void* message UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSClearAndEnableSDInterrupt(u8 sdio UNUSED)
{
	// The controller goes on while the driver waits. An interrupt that is still active makes the wait end at once
	if (IsInterruptActive())
		MockUselessWaits++;
	else if (MockTransferLeft != 0 && !MockIsStopped)
		RunTransfer();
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

// ---- Test helpers ----

static SdiState State;
static void* QueueBuf[16];
static void* IrqQueueBuf[8];

static void ResetEnv(bool cardInserted)
{
	memset(SdiMockRegs, 0, sizeof(SdiMockRegs));
	memset(MockCardStorage, 0, sizeof(MockCardStorage));
	for (u32 s = 0; s < MOCK_SD_SECTORS; s++)
	{
		for (u32 i = 0; i < MOCK_SD_BLOCK_SIZE; i++)
			MockCardStorage[s * MOCK_SD_BLOCK_SIZE + i] = (u8)((s * 31U + i) & 0xFFU);
	}

	// Pre-set internal clock stable for SdiSetClock (real hardware stabilizes asynchronously)
	SdiWrite16(SDHC_REG_CLOCK_CTL, SDHC_CCTL_INTCLK_STABLE);
	if (cardInserted)
		MockSetPresentState(SDHC_PS_CARD_INSERTED | SDHC_PS_WRITE_PROTECT); // Inserted & unlocked
	else
		MockSetPresentState(0);

	MockAppCmdPending = false;
	MockForceError = false;
	MockAcmd41Polls = 0;
	MockStatus = 0;
	MockCommandCount = 0;
	MockDmaStops = 0;
	MockIsStopped = false;
	MockTransferLeft = 0;
	MockUselessWaits = 0;
	LastReplyResult = 0;
	ReplyCount = 0;
	NextQueueId = 0;

	// Ensure SdiHardwareInit sees SWRESET cleared immediately
	CHECK_EQUAL(SdiInit(&State, QueueBuf, 16, IrqQueueBuf, 8), IPC_SUCCESS);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	u32 before = ReplyCount;
	SdiProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

static s32 SendIoctl(u32 ioctl, void* inBuf, u32 inLen, void* outBuf, u32 outLen)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTL;
	msg.Request.FileDescriptor = SDI_FD_SLOT0;
	msg.Request.Message.Ioctl.Ioctl = ioctl;
	msg.Request.Message.Ioctl.InputBuffer = inBuf;
	msg.Request.Message.Ioctl.InputLength = inLen;
	msg.Request.Message.Ioctl.IoBuffer = outBuf;
	msg.Request.Message.Ioctl.IoLength = outLen;

	// Keep clock stable when SdiSetClock polls it
	if (ioctl == IOCTL_SDI_SETCLK || ioctl == IOCTL_SDI_RESETCARD)
		SdiWrite16(SDHC_REG_CLOCK_CTL, SDHC_CCTL_INTCLK_STABLE);

	u32 before = ReplyCount;
	SdiProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

static void TestOpenAndHcrRegisters(void)
{
	ResetEnv(true);
	CHECK_EQUAL(SendOpen(SDI_SLOT0_PATH), SDI_FD_SLOT0);
	CHECK_EQUAL(SendOpen("/dev/sdio/slot1"), IPC_ENOENT);

	// 8-bit WRITEHCR / READHCR (e.g. HOST_CTL at 0x28 and POWER_CTL at 0x29 share word 0x28!)
	SdiHcrRequest req;
	u32 out = 0;

	memset(&req, 0, sizeof(req));
	req.Register = SDHC_REG_HOST_CTL;
	req.Width = 1;
	req.Value = 0x06U;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_WRITEHCR, &req, sizeof(req), NULL, 0), IPC_SUCCESS);

	memset(&req, 0, sizeof(req));
	req.Register = SDHC_REG_POWER_CTL;
	req.Width = 1;
	req.Value = 0x0FU;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_WRITEHCR, &req, sizeof(req), NULL, 0), IPC_SUCCESS);

	// Verify both lanes preserved independently inside 32-bit word 0x28
	req.Register = SDHC_REG_HOST_CTL;
	req.Width = 1;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_READHCR, &req, sizeof(req), &out, sizeof(out)), IPC_SUCCESS);
	CHECK_EQUAL(out, 0x06U);

	req.Register = SDHC_REG_POWER_CTL;
	req.Width = 1;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_READHCR, &req, sizeof(req), &out, sizeof(out)), IPC_SUCCESS);
	CHECK_EQUAL(out, 0x0FU);

	// 4-bit bus width helper
	u32 width = 4;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_SETBUSWIDTH, &width, 4, NULL, 0), IPC_SUCCESS);
	CHECK((SdiRead8(SDHC_REG_HOST_CTL) & SDHC_HCTL_4BIT_MODE) != 0);
	width = 1;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_SETBUSWIDTH, &width, 4, NULL, 0), IPC_SUCCESS);
	CHECK((SdiRead8(SDHC_REG_HOST_CTL) & SDHC_HCTL_4BIT_MODE) == 0);
	width = 8;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_SETBUSWIDTH, &width, 4, NULL, 0), IPC_EINVAL);
}

static void TestResetStatusAndDmaBlockIo(void)
{
	ResetEnv(true);

	// Status before reset: inserted, not initialized
	u32 status = 0;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_GETSTATUS, NULL, 0, &status, 4), IPC_SUCCESS);
	CHECK_EQUAL(status, SDI_STATUS_CARD_INSERTED);

	// Reset card -> runs CMD0, CMD8, CMD55+ACMD41 (x2), CMD2, CMD3 -> returns RCA << 16
	u32 rcaOut = 0;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_RESETCARD, NULL, 0, &rcaOut, 4), IPC_SUCCESS);
	CHECK_EQUAL(rcaOut, (u32)MOCK_SD_RCA << 16);
	CHECK_EQUAL(MockAcmd41Polls, 2);
	CHECK_EQUAL(MockCommandCount, 8); // Every command ran once

	// Status after reset: inserted + initialized + SDHC
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_GETSTATUS, NULL, 0, &status, 4), IPC_SUCCESS);
	CHECK_EQUAL(status, SDI_STATUS_CARD_INSERTED | SDI_STATUS_CARD_INITIALIZED | SDI_STATUS_CARD_SDHC);

	// OCR query
	u32 ocr = 0;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_GETOCR, NULL, 0, &ocr, 4), IPC_SUCCESS);
	CHECK_EQUAL(ocr, MOCK_SD_OCR);

	// Multi-block DMA READ (CMD18): 2 sectors starting at sector 3
	u8 readBuf[2 * MOCK_SD_BLOCK_SIZE] ALIGNED(32);
	u32 resp[4] ALIGNED(32);
	memset(readBuf, 0, sizeof(readBuf));
	memset(resp, 0, sizeof(resp));

	SdiCommandRequest cmd;
	memset(&cmd, 0, sizeof(cmd));
	cmd.Command = SD_CMD_READ_MULTIPLE_BLOCK;
	cmd.CommandType = SDI_CMDTYPE_ADTC;
	cmd.ResponseType = SDI_RESPONSE_R1;
	cmd.Argument = 3;
	cmd.BlockCount = 2;
	cmd.BlockSize = MOCK_SD_BLOCK_SIZE;
	cmd.IsDma = 1;

	IoctlvMessageData vecs[3];
	vecs[0].Data = &cmd;
	vecs[0].Length = sizeof(cmd);
	vecs[1].Data = readBuf;
	vecs[1].Length = sizeof(readBuf);
	vecs[2].Data = resp;
	vecs[2].Length = sizeof(resp);

	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = SDI_FD_SLOT0;
	msg.Request.Message.Ioctlv.Ioctl = IOCTL_SDI_SENDCMD;
	msg.Request.Message.Ioctlv.InputArgc = 2;
	msg.Request.Message.Ioctlv.IoArgc = 1;
	msg.Request.Message.Ioctlv.MessageData = vecs;

	SdiProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, IPC_SUCCESS);
	CHECK_EQUAL(resp[0], 0x00000900U);
	CHECK_BYTES(readBuf, MockCardStorage + 3 * MOCK_SD_BLOCK_SIZE, sizeof(readBuf));

	// Single-block DMA WRITE (CMD24) to sector 5, then verify storage updated
	u8 writeBuf[MOCK_SD_BLOCK_SIZE] ALIGNED(32);
	for (u32 i = 0; i < MOCK_SD_BLOCK_SIZE; i++)
		writeBuf[i] = (u8)(0x5A ^ i);

	memset(&cmd, 0, sizeof(cmd));
	cmd.Command = SD_CMD_WRITE_SINGLE_BLOCK;
	cmd.CommandType = SDI_CMDTYPE_ADTC;
	cmd.ResponseType = SDI_RESPONSE_R1;
	cmd.Argument = 5;
	cmd.BlockCount = 1;
	cmd.BlockSize = MOCK_SD_BLOCK_SIZE;
	cmd.IsDma = 1;
	vecs[1].Data = writeBuf;
	vecs[1].Length = sizeof(writeBuf);

	SdiProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, IPC_SUCCESS);
	CHECK_BYTES(MockCardStorage + 5 * MOCK_SD_BLOCK_SIZE, writeBuf, MOCK_SD_BLOCK_SIZE);

	// Write-protect switch (active low on SDHC_PS_WRITE_PROTECT) -> SDI_STATUS_CARD_LOCKED
	MockSetPresentState(SDHC_PS_CARD_INSERTED);
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_GETSTATUS, NULL, 0, &status, 4), IPC_SUCCESS);
	CHECK((status & SDI_STATUS_CARD_LOCKED) != 0);

	// Card removal clears initialized flag and reports REMOVED
	MockSetPresentState(0);
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_GETSTATUS, NULL, 0, &status, 4), IPC_SUCCESS);
	CHECK_EQUAL(status, SDI_STATUS_CARD_REMOVED);

	// ResetCard with no card returns IPC_ENOENT
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_RESETCARD, NULL, 0, &rcaOut, 4), IPC_ENOENT);
	CHECK_EQUAL(rcaOut, 0);

	// Hardware error on SENDCMD returns IOS_EIO
	ResetEnv(true);
	MockForceError = true;
	memset(&cmd, 0, sizeof(cmd));
	cmd.Command = 13;
	cmd.ResponseType = SDI_RESPONSE_R1;
	CHECK_EQUAL(SendIoctl(IOCTL_SDI_SENDCMD, &cmd, sizeof(cmd), resp, sizeof(resp)), IOS_EIO);
}

static s32 TransferSectors(u8 command, u32 sector, void* data, u32 count)
{
	u32 resp[4] ALIGNED(32);
	SdiCommandRequest cmd;
	memset(&cmd, 0, sizeof(cmd));
	cmd.Command = command;
	cmd.CommandType = SDI_CMDTYPE_ADTC;
	cmd.ResponseType = SDI_RESPONSE_R1;
	cmd.Argument = sector;
	cmd.BlockCount = count;
	cmd.BlockSize = MOCK_SD_BLOCK_SIZE;
	cmd.IsDma = 1;
	return SdiSendCommand(&State, &cmd, data, count * MOCK_SD_BLOCK_SIZE, resp);
}

// The mode of a new command must not start the previous command again: that would write a sector twice
static void TestEveryCommandRunsOnce(void)
{
	ResetEnv(true);
	CHECK_EQUAL(SdiResetCard(&State, NULL), IPC_SUCCESS);

	u8 data[MOCK_SD_BLOCK_SIZE] ALIGNED(32);
	memset(data, 0x77, sizeof(data));
	const u32 before = MockCommandCount;
	CHECK_EQUAL(TransferSectors(SD_CMD_WRITE_SINGLE_BLOCK, 2, data, 1), IPC_SUCCESS);
	CHECK_EQUAL(TransferSectors(SD_CMD_READ_SINGLE_BLOCK, 2, data, 1), IPC_SUCCESS);
	CHECK_EQUAL(TransferSectors(SD_CMD_READ_SINGLE_BLOCK, 3, data, 1), IPC_SUCCESS);
	CHECK_EQUAL(MockCommandCount, before + 3);
	CHECK_BYTES(data, MockCardStorage + 3 * MOCK_SD_BLOCK_SIZE, sizeof(data));

	// The end of the command must not keep waking up the driver while the data is still on its way
	CHECK_EQUAL(MockUselessWaits, 0);
}

// The controller stops when the memory address reaches a multiple of 512 KB
static void TestTransferAcrossDmaBoundary(void)
{
	static u8 area[0x80000U + 8 * MOCK_SD_BLOCK_SIZE] ALIGNED(32);
	const u32 boundary = ((u32)area + 4 * MOCK_SD_BLOCK_SIZE + 0x7FFFFU) & ~0x7FFFFU;
	u8* data = (u8*)(boundary - 3 * MOCK_SD_BLOCK_SIZE);
	CHECK(data >= area && data + 5 * MOCK_SD_BLOCK_SIZE <= area + sizeof(area));

	ResetEnv(true);
	CHECK_EQUAL(SdiResetCard(&State, NULL), IPC_SUCCESS);
	CHECK_EQUAL(TransferSectors(SD_CMD_READ_MULTIPLE_BLOCK, 6, data, 5), IPC_SUCCESS);
	CHECK_EQUAL(MockDmaStops, 1);
	CHECK_BYTES(data, MockCardStorage + 6 * MOCK_SD_BLOCK_SIZE, 5 * MOCK_SD_BLOCK_SIZE);

	for (u32 i = 0; i < 5 * MOCK_SD_BLOCK_SIZE; i++)
		data[i] = (u8)(i * 7);
	CHECK_EQUAL(TransferSectors(SD_CMD_WRITE_MULTI_BLOCK, 1, data, 5), IPC_SUCCESS);
	CHECK_EQUAL(MockDmaStops, 2);
	CHECK_BYTES(MockCardStorage + MOCK_SD_BLOCK_SIZE, data, 5 * MOCK_SD_BLOCK_SIZE);
	CHECK_EQUAL(MockUselessWaits, 0);
}

int main(void)
{
	TestOpenAndHcrRegisters();
	TestResetStatusAndDmaBlockIo();
	TestEveryCommandRunsOnce();
	TestTransferAcrossDmaBoundary();
	return TestFinish("sdi");
}
