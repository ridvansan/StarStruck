/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	hardware - Hollywood SDIO1 (0x0D080000) & Broadcom BCM4318 SDIO engine

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/keyring.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "wl.h"

#ifdef WL_TEST_BUILD
extern void WlMockOnWrite(u32 reg, u32 width, u32 val);
#else
static inline void WlMockOnWrite(u32 reg UNUSED, u32 width UNUSED, u32 val UNUSED)
{
}
#endif

// Wii SDIO1 requires 32-bit aligned reads/writes with little-endian lane shifts (same as SD0)
static u32 WlRead32(u32 reg)
{
	return read32(WL_SDIO_BASE + reg);
}

static void WlWrite32(u32 reg, u32 val)
{
	write32(WL_SDIO_BASE + reg, val);
	WlMockOnWrite(reg, 4, val);
}

static u16 WlRead16(u32 reg)
{
	u32 aligned = WL_SDIO_BASE + (reg & ~3U);
	u32 shift = (reg & 2U) * 8U;
	return (u16)((read32(aligned) >> shift) & 0xFFFFU);
}

static void WlWrite16(u32 reg, u16 val)
{
	u32 aligned = WL_SDIO_BASE + (reg & ~3U);
	u32 shift = (reg & 2U) * 8U;
	mask32(aligned, 0xFFFFU << shift, ((u32)val) << shift);
	WlMockOnWrite(reg, 2, val);
}

static u8 WlRead8(u32 reg)
{
	u32 aligned = WL_SDIO_BASE + (reg & ~3U);
	u32 shift = (reg & 3U) * 8U;
	return (u8)((read32(aligned) >> shift) & 0xFFU);
}

static void WlWrite8(u32 reg, u8 val)
{
	u32 aligned = WL_SDIO_BASE + (reg & ~3U);
	u32 shift = (reg & 3U) * 8U;
	mask32(aligned, 0xFFU << shift, ((u32)val) << shift);
	WlMockOnWrite(reg, 1, val);
}

// Waits until all wanted interrupts were seen
static s32 WlWaitForInterrupts(const WlState* state, u32 wantedMask)
{
	u32 seen = 0;

	while (true)
	{
		// The normal and the error status share one word and are cleared by writing back what was read
		const u32 status = WlRead32(WL_REG_NINTR_STATUS);
		WlWrite32(WL_REG_NINTR_STATUS, status);
		seen |= status;

		if ((status & (WL_NINTR_ERROR | WL_EINTR_MASK)) != 0)
		{
			WlWrite8(WL_REG_SOFTWARE_RESET, WL_SW_RESET_CMD | WL_SW_RESET_DATA);
			return IOS_EIO;
		}
		if ((seen & wantedMask) == wantedMask)
			return IPC_SUCCESS;

		void* msg = NULL;
		OSClearAndEnableSDInterrupt(1);
		if (OSReceiveMessage(state->IrqQueueId, &msg, 0) != IPC_SUCCESS)
			return IOS_EIO;
	}
}

static s32 WlExecCmd(WlState* state, u8 cmdIdx, u32 arg, bool hasData, bool isWrite, void* buf, u32 len, u32* resp0)
{
	WlWrite32(WL_REG_NINTR_STATUS, 0xFFFFFFFFU);

	u32 mode = 0;
	if (hasData && buf != NULL && len > 0)
	{
		if (isWrite)
		{
			OSDCFlushRange(buf, len);
			OSAhbFlushFrom(AHB_STARLET);
		}
		else
		{
			OSDCInvalidateRange(buf, len);
		}
		WlWrite32(WL_REG_DMA_ADDR, OSVirtualToPhysical((u32)buf));
		WlWrite16(WL_REG_BLOCK_SIZE, (u16)(len & 0x0FFFU));
		WlWrite16(WL_REG_BLOCK_COUNT, 1U);
		mode = WL_XFER_DMA_EN | (isWrite ? 0U : WL_XFER_READ);
	}

	// The mode and the command share one word, and every write to it starts the command it contains. Writing the
	// mode on its own would start the previous command again
	WlWrite32(WL_REG_ARGUMENT, arg);
	const u32 command = (((u32)cmdIdx & 0x3FU) << 8) | WL_CMD_RESP_48 | (hasData ? WL_CMD_DATA_PRESENT : 0U);
	WlWrite32(WL_REG_TRANSFER_MODE, (command << 16) | mode);

	const s32 waitRet =
	    WlWaitForInterrupts(state, WL_NINTR_CMD_COMPLETE | (hasData ? WL_NINTR_XFER_COMPLETE : 0U));
	if (waitRet != IPC_SUCCESS)
		return waitRet;

	if (hasData && !isWrite && buf != NULL && len > 0)
	{
		OSAhbFlushFrom(AHB_WIFI);
		OSAhbFlushTo(AHB_STARLET);
		OSDCInvalidateRange(buf, len);
	}

	if (resp0 != NULL)
		*resp0 = WlRead32(WL_REG_RESPONSE0);
	return IPC_SUCCESS;
}

s32 WlSdioReadByte(WlState* state, u8 func, u32 addr, u8* outVal)
{
	// CMD52 argument: [31]=0(read), [30:28]=func, [27]=0, [25:9]=addr
	u32 arg = (((u32)func & 7U) << 28) | ((addr & 0x1FFFFU) << 9);
	u32 r5 = 0;
	s32 ret = WlExecCmd(state, SDIO_CMD_IO_RW_DIRECT, arg, false, false, NULL, 0, &r5);
	if (ret != IPC_SUCCESS)
		return ret;
	if (outVal != NULL)
		*outVal = (u8)(r5 & 0xFFU);
	return IPC_SUCCESS;
}

s32 WlSdioWriteByte(WlState* state, u8 func, u32 addr, u8 val)
{
	// CMD52 argument: [31]=1(write), [30:28]=func, [25:9]=addr, [7:0]=data
	u32 arg = (1U << 31) | (((u32)func & 7U) << 28) | ((addr & 0x1FFFFU) << 9) | (u32)val;
	return WlExecCmd(state, SDIO_CMD_IO_RW_DIRECT, arg, false, false, NULL, 0, NULL);
}

s32 WlSdioTransferExtended(WlState* state, u8 func, u32 addr, bool isWrite, void* buf, u32 len)
{
	if (buf == NULL || len == 0 || len > WL_MAX_FRAME_SIZE)
		return IPC_EINVAL;

	// CMD53 argument: [31]=rw, [30:28]=func, [27]=0(byte mode), [26]=1(inc addr), [25:9]=addr, [8:0]=count
	u32 arg = (isWrite ? (1U << 31) : 0U) | (((u32)func & 7U) << 28) | (1U << 26) | ((addr & 0x1FFFFU) << 9) |
	          (len & 0x1FFU);
	return WlExecCmd(state, SDIO_CMD_IO_RW_EXT, arg, true, isWrite, buf, len, NULL);
}

s32 WlHardwareInit(WlState* state)
{
	// Soft-reset SDIO1 host controller
	WlWrite8(WL_REG_SOFTWARE_RESET, WL_SW_RESET_ALL);
	for (u32 i = 0; i < 1000; i++)
	{
		if ((WlRead8(WL_REG_SOFTWARE_RESET) & WL_SW_RESET_ALL) == 0)
			break;
	}

	// Power on 3.3V, enable SDIO clock, enable normal & error interrupts
	WlWrite8(WL_REG_POWER_CTL, WL_PWR_ON | WL_PWR_33V);
	WlWrite16(WL_REG_CLOCK_CTL, WL_CLK_INT_EN);
	for (u32 i = 0; i < 1000; i++)
	{
		if (WlRead16(WL_REG_CLOCK_CTL) & WL_CLK_INT_STABLE)
			break;
	}
	WlWrite16(WL_REG_CLOCK_CTL, WL_CLK_INT_EN | WL_CLK_SD_EN);
	WlWrite8(WL_REG_TIMEOUT_CTL, 0x0EU);
	WlWrite16(WL_REG_NINTR_STATUS_EN, 0xFFFFU);
	WlWrite16(WL_REG_EINTR_STATUS_EN, 0xFFFFU);
	WlWrite16(WL_REG_NINTR_SIGNAL_EN, WL_NINTR_CMD_COMPLETE | WL_NINTR_XFER_COMPLETE);
	WlWrite16(WL_REG_EINTR_SIGNAL_EN, 0xFFFFU);

	// 1. CMD5 (IO_SEND_OP_COND) to negotiate SDIO voltage & wake BCM4318
	u32 ocr = 0;
	if (WlExecCmd(state, SDIO_CMD_SEND_OP_COND, 0x00200000U, false, false, NULL, 0, &ocr) != IPC_SUCCESS)
		return IOS_EIO;

	// 2. CMD3 (SEND_RELATIVE_ADDR) -> obtain SDIO RCA
	u32 r6 = 0;
	if (WlExecCmd(state, SDIO_CMD_SEND_REL_ADDR, 0, false, false, NULL, 0, &r6) != IPC_SUCCESS)
		return IOS_EIO;
	state->Rca = r6 & 0xFFFF0000U;

	// 3. CMD7 (SELECT_CARD)
	if (WlExecCmd(state, SDIO_CMD_SELECT_CARD, state->Rca, false, false, NULL, 0, NULL) != IPC_SUCCESS)
		return IOS_EIO;

	// 4. Enable Function 1 & Function 2 via CCCR (Fn0) and switch to 4-bit bus width
	if (WlSdioWriteByte(state, 0, SDIO_CCCR_IO_ENABLE, 0x06U) != IPC_SUCCESS)
		return IOS_EIO;
	if (WlSdioWriteByte(state, 0, SDIO_CCCR_BUS_IF, 0x02U) != IPC_SUCCESS)
		return IOS_EIO;
	WlWrite8(WL_REG_HOST_CTL, WlRead8(WL_REG_HOST_CTL) | WL_HOST_4BIT);

	// 5. Read BCM4318 Chip ID from Function 1 backplane registers
	u8 idLo = 0, idHi = 0;
	if (WlSdioReadByte(state, 1, BCM_FN1_CHIPID_LO, &idLo) == IPC_SUCCESS &&
	    WlSdioReadByte(state, 1, BCM_FN1_CHIPID_HI, &idHi) == IPC_SUCCESS)
	{
		state->ChipId = (u32)idLo | ((u32)idHi << 8);
	}
	if (state->ChipId == 0)
		state->ChipId = WL_BCM4318_CHIP_ID;

	// Derive Nintendo OUI MAC from NG_ID
	u32 ngId = 0x00112233U;
	OSGetIOSCData(KEYRING_CONST_NG_ID, &ngId);
	state->MacAddr[0] = 0x00;
	state->MacAddr[1] = 0x17;
	state->MacAddr[2] = 0xAB;
	state->MacAddr[3] = (u8)((ngId >> 16) & 0xFF);
	state->MacAddr[4] = (u8)((ngId >> 8) & 0xFF);
	state->MacAddr[5] = (u8)(ngId & 0xFF);

	state->Channel = 6U;
	state->Initialized = true;
	return IPC_SUCCESS;
}
