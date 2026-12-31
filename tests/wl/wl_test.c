/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	wl_test - unit tests for WL (/dev/wl0) Broadcom BCM4318 SDIO1 driver

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/ipc.h>
#include <ios/keyring.h>
#include <ios/syscalls.h>
#include <ios/wl.h>
#include <string.h>

#include "runtime/test.h"

u32 WlMockRegs[0x40] ALIGNED(32);

#include "wl.h"

// ---- Mock Broadcom BCM4318 SDIO1 hardware ----

static u8 MockCccr[0x20];
static u8 MockFn1Regs[0x20];
static u8 MockFifo[256];
static u32 MockFifoLen;

// What the two interrupt status registers really contain
static u32 MockStatus;
static u32 MockCommandCount;
static bool MockTransferPending;
static bool MockForceError;
static bool MockLoseData;
static s32 LastReplyResult;
static u32 ReplyCount;
static s32 NextQueueId;

static void SetReg16(u32 reg, u16 val)
{
	u32 wordIdx = (reg & ~3U) / 4U;
	u32 shift = (reg & 2U) * 8U;
	WlMockRegs[wordIdx] = (WlMockRegs[wordIdx] & ~(0xFFFFU << shift)) | ((u32)val << shift);
}

static u16 GetReg16(u32 reg)
{
	u32 wordIdx = (reg & ~3U) / 4U;
	u32 shift = (reg & 2U) * 8U;
	return (u16)((WlMockRegs[wordIdx] >> shift) & 0xFFFFU);
}

static void SetStatus(u32 bits)
{
	MockStatus |= bits;
	WlMockRegs[WL_REG_NINTR_STATUS / 4U] = MockStatus;
}

void WlMockOnWrite(u32 reg, u32 width UNUSED, u32 val)
{
	if (reg == WL_REG_SOFTWARE_RESET && (val & WL_SW_RESET_ALL))
	{
		memset(WlMockRegs, 0, sizeof(WlMockRegs));
		return;
	}
	if (reg == WL_REG_CLOCK_CTL && (val & WL_CLK_INT_EN))
	{
		SetReg16(WL_REG_CLOCK_CTL, (u16)(val | WL_CLK_INT_STABLE));
		return;
	}
	// Every write reaches the controller as a whole word
	if ((reg & ~3U) == WL_REG_NINTR_STATUS)
	{
		MockStatus &= ~WlMockRegs[WL_REG_NINTR_STATUS / 4U];
		WlMockRegs[WL_REG_NINTR_STATUS / 4U] = MockStatus;
		return;
	}
	if ((reg & ~3U) == WL_REG_TRANSFER_MODE)
	{
		u8 cmd = (u8)((WlMockRegs[WL_REG_TRANSFER_MODE / 4U] >> 24) & 0x3FU);
		u32 arg = WlMockRegs[WL_REG_ARGUMENT / 4U];
		MockCommandCount++;
		if (MockForceError)
		{
			SetStatus(WL_NINTR_ERROR | (1U << 16));
			return;
		}
		if (cmd == SDIO_CMD_SEND_OP_COND)
		{
			WlMockRegs[WL_REG_RESPONSE0 / 4U] = 0xA0200000U; // Ready, 2 I/O functions
		}
		else if (cmd == SDIO_CMD_SEND_REL_ADDR)
		{
			WlMockRegs[WL_REG_RESPONSE0 / 4U] = 0x43180000U; // RCA = 0x4318
		}
		else if (cmd == SDIO_CMD_IO_RW_DIRECT)
		{
			bool isWrite = (arg >> 31) != 0;
			u8 func = (u8)((arg >> 28) & 7U);
			u32 addr = (arg >> 9) & 0x1FFFFU;
			u8 data = (u8)(arg & 0xFFU);
			u8* bank = (func == 0) ? MockCccr : MockFn1Regs;
			if (addr < 0x20U)
			{
				if (isWrite)
					bank[addr] = data;
				else
					data = bank[addr];
			}
			WlMockRegs[WL_REG_RESPONSE0 / 4U] = data;
		}
		else if (cmd == SDIO_CMD_IO_RW_EXT)
		{
			bool isWrite = (arg >> 31) != 0;
			u32 len = GetReg16(WL_REG_BLOCK_SIZE) & 0x0FFFU;
			u8* dma = (u8*)WlMockRegs[WL_REG_DMA_ADDR / 4U];
			if (isWrite)
			{
				u32 n = len < sizeof(MockFifo) ? len : sizeof(MockFifo);
				memcpy(MockFifo, dma, n);
				MockFifoLen = n;
			}
			else
			{
				u32 n = len < MockFifoLen ? len : MockFifoLen;
				memcpy(dma, MockFifo, n);
			}
		}
		MockTransferPending = cmd == SDIO_CMD_IO_RW_EXT;
		SetStatus(WL_NINTR_CMD_COMPLETE);
	}
}

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, WL_DEVICE_PATH) == 0);
	return IPC_SUCCESS;
}

s32 OSRegisterEventHandler(u8 device, s32 queueid UNUSED, void* message UNUSED)
{
	CHECK_EQUAL(device, IRQ_WIFI);
	return IPC_SUCCESS;
}

static bool IsInterruptActive(void)
{
	return (MockStatus & WlMockRegs[WL_REG_NINTR_SIGNAL_EN / 4U]) != 0;
}

s32 OSClearAndEnableSDInterrupt(u8 sdio)
{
	CHECK_EQUAL(sdio, 1U);

	// The data ends after the command, while the driver waits
	if (!IsInterruptActive() && MockTransferPending)
	{
		MockTransferPending = false;
		SetStatus(MockLoseData ? WL_NINTR_ERROR | (1U << 20) : WL_NINTR_XFER_COMPLETE);
	}
	return IPC_SUCCESS;
}

s32 OSReceiveMessage(s32 queueid UNUSED, void* message, MessageQueueFlags flags UNUSED)
{
	// A driver that waits without an interrupt never wakes up
	CHECK(IsInterruptActive());
	if (!IsInterruptActive())
		return IPC_EINVAL;

	if (message != NULL)
		*(void**)message = WL_MSG_IRQ;
	return IPC_SUCCESS;
}

s32 OSResourceReply(IpcMessage* message UNUSED, s32 requestReturnValue)
{
	LastReplyResult = requestReturnValue;
	ReplyCount++;
	return IPC_SUCCESS;
}

s32 OSGetIOSCData(u32 keyHandle, u32* value)
{
	if (keyHandle == KEYRING_CONST_NG_ID && value != NULL)
	{
		*value = 0x00556677U;
		return IPC_SUCCESS;
	}
	return IPC_EINVAL;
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

// ---- Helpers & Tests ----

static WlState State;
static void* QueueBuf[16];
static void* IrqQueueBuf[8];

static void ResetEnv(void)
{
	memset(WlMockRegs, 0, sizeof(WlMockRegs));
	memset(MockCccr, 0, sizeof(MockCccr));
	memset(MockFn1Regs, 0, sizeof(MockFn1Regs));
	memset(MockFifo, 0, sizeof(MockFifo));
	MockFifoLen = 0;
	MockStatus = 0;
	MockCommandCount = 0;
	MockTransferPending = false;
	MockForceError = false;
	MockLoseData = false;

	// BCM4318 Chip ID (0x4318 little-endian in Fn1 0x00/0x01)
	MockFn1Regs[BCM_FN1_CHIPID_LO] = 0x18;
	MockFn1Regs[BCM_FN1_CHIPID_HI] = 0x43;

	LastReplyResult = 0;
	ReplyCount = 0;
	NextQueueId = 0;

	CHECK_EQUAL(WlInit(&State, QueueBuf, 16, IrqQueueBuf, 8), IPC_SUCCESS);
}

static s32 SendIoctl(u32 ioctl, void* inBuf, u32 inLen, void* outBuf, u32 outLen)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTL;
	msg.Request.FileDescriptor = WL_FD_HANDLE;
	msg.Request.Message.Ioctl.Ioctl = ioctl;
	msg.Request.Message.Ioctl.InputBuffer = inBuf;
	msg.Request.Message.Ioctl.InputLength = inLen;
	msg.Request.Message.Ioctl.IoBuffer = outBuf;
	msg.Request.Message.Ioctl.IoLength = outLen;
	WlProcessMessage(&State, &msg);
	return LastReplyResult;
}

static void TestSdioInitRegAccessAndFrameLoopback(void)
{
	ResetEnv();
	CHECK(State.Initialized);
	CHECK_EQUAL(State.ChipId, WL_BCM4318_CHIP_ID);
	CHECK_EQUAL(State.Rca, 0x43180000U);
	CHECK_EQUAL(MockCccr[SDIO_CCCR_IO_ENABLE], 0x06U);
	CHECK_EQUAL(MockCccr[SDIO_CCCR_BUS_IF], 0x02U);

	// MAC address
	u8 mac[6];
	CHECK_EQUAL(SendIoctl(IOCTL_WL_GET_MAC, NULL, 0, mac, sizeof(mac)), IPC_SUCCESS);
	const u8 expMac[6] = { 0x00, 0x17, 0xAB, 0x55, 0x66, 0x77 };
	CHECK_BYTES(mac, expMac, 6);

	// CMD52 write & read back register
	const u32 commandsBefore = MockCommandCount;
	WlRegRequest wreq = { 1, 0x0A, 0x5E };
	CHECK_EQUAL(SendIoctl(IOCTL_WL_WRITE_REG, &wreq, sizeof(wreq), NULL, 0), IPC_SUCCESS);
	u32 rval = 0;
	CHECK_EQUAL(SendIoctl(IOCTL_WL_READ_REG, &wreq, sizeof(wreq), &rval, sizeof(rval)), IPC_SUCCESS);
	CHECK_EQUAL(rval, 0x5EU);
	CHECK_EQUAL(MockCommandCount, commandsBefore + 2); // Every command ran once

	// Assoc & status
	WlAssocRequest assoc;
	memset(&assoc, 0, sizeof(assoc));
	assoc.Channel = 11;
	assoc.SsidLength = 7;
	memcpy(assoc.Ssid, "WiiWiFi", 7);
	CHECK_EQUAL(SendIoctl(IOCTL_WL_ASSOC, &assoc, sizeof(assoc), NULL, 0), IPC_SUCCESS);

	WlStatus st;
	CHECK_EQUAL(SendIoctl(IOCTL_WL_GET_STATUS, NULL, 0, &st, sizeof(st)), IPC_SUCCESS);
	CHECK_EQUAL(st.LinkUp, 1U);
	CHECK_EQUAL(st.Channel, 11U);

	// CMD53 DMA TX & RX frame loopback
	u8 txFrame[32] ALIGNED(32);
	u8 rxFrame[32] ALIGNED(32);
	for (u32 i = 0; i < 32; i++)
		txFrame[i] = (u8)(0x80 + i);
	memset(rxFrame, 0, sizeof(rxFrame));

	IoctlvMessageData txVec[1] = { { txFrame, 32 } };
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = WL_FD_HANDLE;
	msg.Request.Message.Ioctlv.Ioctl = IOCTLV_WL_SEND_FRAME;
	msg.Request.Message.Ioctlv.InputArgc = 1;
	msg.Request.Message.Ioctlv.MessageData = txVec;
	WlProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, 32);
	CHECK(!MockTransferPending); // The driver waited for the data, not only for the command

	IoctlvMessageData rxVec[1] = { { rxFrame, 32 } };
	msg.Request.Message.Ioctlv.Ioctl = IOCTLV_WL_RECV_FRAME;
	msg.Request.Message.Ioctlv.InputArgc = 0;
	msg.Request.Message.Ioctlv.IoArgc = 1;
	msg.Request.Message.Ioctlv.MessageData = rxVec;
	WlProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, 32);
	CHECK_BYTES(rxFrame, txFrame, 32);

	// The command works, but the data does not arrive. That is noticed while the driver waits
	MockLoseData = true;
	WlProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, IOS_EIO);
	MockLoseData = false;

	CHECK_EQUAL(SendIoctl(IOCTL_WL_DISASSOC, NULL, 0, NULL, 0), IPC_SUCCESS);
	CHECK(!State.LinkUp);

	// An error has its own interrupt, the command never completes
	MockForceError = true;
	CHECK_EQUAL(SendIoctl(IOCTL_WL_READ_REG, &wreq, sizeof(wreq), &rval, sizeof(rval)), IOS_EIO);
	MockForceError = false;
	CHECK_EQUAL(SendIoctl(IOCTL_WL_READ_REG, &wreq, sizeof(wreq), &rval, sizeof(rval)), IPC_SUCCESS);
}

int main(void)
{
	TestSdioInitRegAccessAndFrameLoopback();
	return TestFinish("wl");
}
