/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	hardware - Wii Hollywood SDHCI controller register access and DMA transfers

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/errno.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "sdi.h"

#ifdef SDI_TEST_BUILD
void SdiMockOnWrite(u32 reg);
#endif

// Wii Hollywood SDHC requires 32-bit aligned bus accesses with little-endian byte lanes
u32 SdiRead32(u32 reg)
{
	return read32(SDI_HW_BASE + (reg & ~3U));
}

u16 SdiRead16(u32 reg)
{
	u32 word = read32(SDI_HW_BASE + (reg & ~3U));
	return (u16)((reg & 2U) ? (word >> 16) : (word & 0xFFFFU));
}

u8 SdiRead8(u32 reg)
{
	u32 shift = (reg & 3U) * 8U;
	return (u8)((read32(SDI_HW_BASE + (reg & ~3U)) >> shift) & 0xFFU);
}

void SdiWrite32(u32 reg, u32 val)
{
	write32(SDI_HW_BASE + (reg & ~3U), val);
#ifdef SDI_TEST_BUILD
	SdiMockOnWrite(reg);
#endif
}

void SdiWrite16(u32 reg, u16 val)
{
	u32 aligned = SDI_HW_BASE + (reg & ~3U);
	if (reg & 2U)
		mask32(aligned, 0xFFFF0000U, ((u32)val) << 16);
	else
		mask32(aligned, 0x0000FFFFU, (u32)val);
#ifdef SDI_TEST_BUILD
	SdiMockOnWrite(reg);
#endif
}

void SdiWrite8(u32 reg, u8 val)
{
	u32 shift = (reg & 3U) * 8U;
	u32 aligned = SDI_HW_BASE + (reg & ~3U);
	mask32(aligned, 0xFFU << shift, ((u32)val) << shift);
#ifdef SDI_TEST_BUILD
	SdiMockOnWrite(reg);
#endif
}

static bool IsReadDataCommand(u32 cmdIndex)
{
	switch (cmdIndex)
	{
		case SD_CMD_WRITE_SINGLE_BLOCK:
		case SD_CMD_WRITE_MULTI_BLOCK:
			return false;
		default:
			return true;
	}
}

static u16 BuildCommandRegister(const SdiCommandRequest* cmd, bool hasData)
{
	u16 reg = (u16)((cmd->Command & 0x3FU) << 8);

	switch (cmd->ResponseType)
	{
		case SDI_RESPONSE_NONE:
			reg |= SDHC_CMD_RESP_NONE;
			break;
		case SDI_RESPONSE_R2:
			reg |= SDHC_CMD_RESP_136 | SDHC_CMD_CRC_CHECK;
			break;
		case SDI_RESPONSE_R3:
		case SDI_RESPONSE_R4:
			reg |= SDHC_CMD_RESP_48;
			break;
		case SDI_RESPONSE_R1B:
			reg |= SDHC_CMD_RESP_48_BUSY | SDHC_CMD_CRC_CHECK | SDHC_CMD_INDEX_CHECK;
			break;
		default:
			reg |= SDHC_CMD_RESP_48 | SDHC_CMD_CRC_CHECK | SDHC_CMD_INDEX_CHECK;
			break;
	}

	if (hasData)
		reg |= SDHC_CMD_DATA_PRESENT;

	return reg;
}

// Waits until all wanted interrupts were seen
static s32 WaitForInterruptMask(SdiState* state, u32 wantedMask)
{
	u32 seen = 0;

	while (true)
	{
		// The normal and the error status share one word and are cleared by writing back what was read. An
		// interrupt that is not cleared would come back at once, instead of waiting for the next one
		const u32 status = SdiRead32(SDHC_REG_NINTR_STATUS);
		SdiWrite32(SDHC_REG_NINTR_STATUS, status);
		seen |= status;

		if ((status & (SDHC_NINTR_ERROR | SDHC_EINTR_MASK)) != 0)
		{
			SdiWrite8(SDHC_REG_SOFTWARE_RESET, SDHC_SWRESET_CMD | SDHC_SWRESET_DAT);
			return IOS_EIO;
		}
		if ((seen & wantedMask) == wantedMask)
			return IPC_SUCCESS;

		// The controller stops at a DMA boundary, writing the address makes it go on
		if (status & SDHC_NINTR_DMA_INT)
			SdiWrite32(SDHC_REG_DMA_ADDR, SdiRead32(SDHC_REG_DMA_ADDR));

		void* msg = NULL;
		OSClearAndEnableSDInterrupt(0);
		if (OSReceiveMessage(state->IrqQueueId, &msg, 0) < 0)
			return IOS_EIO;
	}
}

void SdiHardwareInit(SdiState* state)
{
	state->CardRca = 0;
	state->CardOcr = 0;
	state->CardInitialized = false;
	state->CardIsSdhc = false;

	// Software reset controller and enable normal + error status reporting
	SdiWrite8(SDHC_REG_SOFTWARE_RESET, SDHC_SWRESET_ALL);
	for (u32 i = 0; i < 1000 && (SdiRead8(SDHC_REG_SOFTWARE_RESET) & SDHC_SWRESET_ALL); i++)
		;

	SdiWrite8(SDHC_REG_TIMEOUT_CTL, 0x0EU);
	SdiWrite8(SDHC_REG_POWER_CTL, SDHC_PCTL_3_3V | SDHC_PCTL_BUS_POWER);
	SdiWrite16(SDHC_REG_NINTR_STATUS_EN, 0x01FFU);
	SdiWrite16(SDHC_REG_EINTR_STATUS_EN, 0x01FFU);
	SdiWrite16(SDHC_REG_NINTR_SIGNAL_EN,
	           SDHC_NINTR_CMD_COMPLETE | SDHC_NINTR_XFER_COMPLETE | SDHC_NINTR_DMA_INT | SDHC_NINTR_CARD_INSERT |
	               SDHC_NINTR_CARD_REMOVE);
	SdiWrite16(SDHC_REG_EINTR_SIGNAL_EN, 0x01FFU);
}

s32 SdiSetClock(u32 divider)
{
	// Disable SDCLK before changing divisor
	SdiWrite16(SDHC_REG_CLOCK_CTL, 0);

	if (divider == 0)
		return IPC_SUCCESS;

	u16 reg = (u16)(((divider & 0xFFU) << 8) | SDHC_CCTL_INTCLK_EN);
	SdiWrite16(SDHC_REG_CLOCK_CTL, reg);

	for (u32 tries = 0; tries < 10000; tries++)
	{
		if (SdiRead16(SDHC_REG_CLOCK_CTL) & SDHC_CCTL_INTCLK_STABLE)
		{
			SdiWrite16(SDHC_REG_CLOCK_CTL, reg | SDHC_CCTL_SDCLK_EN);
			return IPC_SUCCESS;
		}
	}

	return IOS_EIO;
}

s32 SdiSendCommand(SdiState* state, const SdiCommandRequest* cmd, void* dataBuf, u32 dataLen, u32* respOut)
{
	if (cmd == NULL)
		return IPC_EINVAL;

	bool hasData = (dataBuf != NULL && cmd->BlockCount > 0 && cmd->BlockSize > 0);
	u32 totalBytes = hasData ? (cmd->BlockCount * cmd->BlockSize) : 0U;
	if (hasData && totalBytes > dataLen)
		return IPC_EINVAL;

	// Wait until command (and data, if needed) lines are free
	u32 inhibitMask = hasData ? (SDHC_PS_CMD_INHIBIT | SDHC_PS_DAT_INHIBIT) : SDHC_PS_CMD_INHIBIT;
	for (u32 tries = 0; tries < 10000 && (SdiRead32(SDHC_REG_PRESENT_STATE) & inhibitMask); tries++)
		;

	// Clear stale interrupt flags
	SdiWrite32(SDHC_REG_NINTR_STATUS, 0xFFFFFFFFU);

	u16 xferMode = 0;
	bool isRead = true;
	if (hasData)
	{
		isRead = IsReadDataCommand(cmd->Command);
		if (isRead)
			OSDCInvalidateRange(dataBuf, totalBytes);
		else
			OSDCFlushRange(dataBuf, totalBytes);
		OSAhbFlushTo(AHB_SDHC);

		u32 physAddr = OSVirtualToPhysical((u32)dataBuf);
		SdiWrite32(SDHC_REG_DMA_ADDR, physAddr);
		// 512 KB host DMA buffer boundary (bits 14:12 = 7) + block size
		SdiWrite16(SDHC_REG_BLOCK_SIZE, (u16)((7U << 12) | (cmd->BlockSize & 0x0FFFU)));
		SdiWrite16(SDHC_REG_BLOCK_COUNT, (u16)cmd->BlockCount);

		xferMode = SDHC_TM_DMA_ENABLE;
		if (isRead)
			xferMode |= SDHC_TM_READ_MODE;
		if (cmd->BlockCount > 1)
			xferMode |= SDHC_TM_MULTI_BLOCK | SDHC_TM_BLOCK_COUNT_ENABLE | SDHC_TM_AUTO_CMD12_ENABLE;
	}

	SdiWrite32(SDHC_REG_ARGUMENT, cmd->Argument);
	// Both registers share one word, and every write to it starts the command it contains. Writing the mode on its
	// own would start the previous command again
	SdiWrite32(SDHC_REG_TRANSFER_MODE, ((u32)BuildCommandRegister(cmd, hasData) << 16) | xferMode);

	u32 waitMask = hasData ? (SDHC_NINTR_CMD_COMPLETE | SDHC_NINTR_XFER_COMPLETE) : SDHC_NINTR_CMD_COMPLETE;
	s32 ret = WaitForInterruptMask(state, waitMask);

	if (hasData)
	{
		OSAhbFlushFrom(AHB_SDHC);
		if (isRead)
			OSDCInvalidateRange(dataBuf, totalBytes);
	}

	if (ret != IPC_SUCCESS)
		return ret;

	if (respOut != NULL)
	{
		respOut[0] = SdiRead32(SDHC_REG_RESPONSE0);
		respOut[1] = SdiRead32(SDHC_REG_RESPONSE1);
		respOut[2] = SdiRead32(SDHC_REG_RESPONSE2);
		respOut[3] = SdiRead32(SDHC_REG_RESPONSE3);
	}

	return IPC_SUCCESS;
}

s32 SdiResetCard(SdiState* state, u32* outRca)
{
	SdiHardwareInit(state);

	if ((SdiRead32(SDHC_REG_PRESENT_STATE) & SDHC_PS_CARD_INSERTED) == 0)
	{
		if (outRca != NULL)
			*outRca = 0;
		return IPC_ENOENT;
	}

	// Start with 400 KHz identification clock (divisor 0x40)
	s32 ret = SdiSetClock(0x40U);
	if (ret != IPC_SUCCESS)
		return ret;

	// CMD0: GO_IDLE_STATE
	SdiCommandRequest cmd;
	u32 resp[4];
	memset(&cmd, 0, sizeof(cmd));
	cmd.Command = SD_CMD_GO_IDLE_STATE;
	cmd.CommandType = SDI_CMDTYPE_BC;
	cmd.ResponseType = SDI_RESPONSE_NONE;
	ret = SdiSendCommand(state, &cmd, NULL, 0, NULL);
	if (ret != IPC_SUCCESS)
		return ret;

	// CMD8: SEND_IF_COND (0x1AA = 2.7-3.6V + check pattern 0xAA)
	bool isV2 = false;
	memset(&cmd, 0, sizeof(cmd));
	cmd.Command = SD_CMD_SEND_IF_COND;
	cmd.CommandType = SDI_CMDTYPE_BCR;
	cmd.ResponseType = SDI_RESPONSE_R6;
	cmd.Argument = 0x000001AAU;
	if (SdiSendCommand(state, &cmd, NULL, 0, resp) == IPC_SUCCESS && (resp[0] & 0xFFU) == 0xAAU)
		isV2 = true;

	// Loop CMD55 + ACMD41 until OCR power-up bit (bit 31) is set
	u32 ocr = 0;
	for (u32 tries = 0; tries < 100; tries++)
	{
		memset(&cmd, 0, sizeof(cmd));
		cmd.Command = SD_CMD_APP_CMD;
		cmd.CommandType = SDI_CMDTYPE_AC;
		cmd.ResponseType = SDI_RESPONSE_R1;
		ret = SdiSendCommand(state, &cmd, NULL, 0, resp);
		if (ret != IPC_SUCCESS)
			return ret;

		memset(&cmd, 0, sizeof(cmd));
		cmd.Command = SD_ACMD_SEND_OP_COND;
		cmd.CommandType = SDI_CMDTYPE_BCR;
		cmd.ResponseType = SDI_RESPONSE_R3;
		cmd.Argument = isV2 ? 0x40300000U : 0x00300000U;
		ret = SdiSendCommand(state, &cmd, NULL, 0, resp);
		if (ret != IPC_SUCCESS)
			return ret;

		ocr = resp[0];
		if (ocr & 0x80000000U)
			break;
	}

	if ((ocr & 0x80000000U) == 0)
		return IOS_EIO;

	// CMD2: ALL_SEND_CID
	memset(&cmd, 0, sizeof(cmd));
	cmd.Command = SD_CMD_ALL_SEND_CID;
	cmd.CommandType = SDI_CMDTYPE_BCR;
	cmd.ResponseType = SDI_RESPONSE_R2;
	ret = SdiSendCommand(state, &cmd, NULL, 0, resp);
	if (ret != IPC_SUCCESS)
		return ret;

	// CMD3: SEND_RELATIVE_ADDR -> returns RCA in upper 16 bits
	memset(&cmd, 0, sizeof(cmd));
	cmd.Command = SD_CMD_SEND_RELATIVE_ADDR;
	cmd.CommandType = SDI_CMDTYPE_BCR;
	cmd.ResponseType = SDI_RESPONSE_R6;
	ret = SdiSendCommand(state, &cmd, NULL, 0, resp);
	if (ret != IPC_SUCCESS)
		return ret;

	state->CardOcr = ocr;
	state->CardRca = (u16)(resp[0] >> 16);
	state->CardInitialized = true;
	state->CardIsSdhc = isV2 && ((ocr & 0x40000000U) != 0);

	// Switch to normal 25 MHz operating clock (divisor 1)
	SdiSetClock(1U);

	if (outRca != NULL)
		*outRca = ((u32)state->CardRca) << 16;

	return IPC_SUCCESS;
}

u32 SdiGetStatus(SdiState* state)
{
	u32 present = SdiRead32(SDHC_REG_PRESENT_STATE);
	u32 status = 0;

	if (present & SDHC_PS_CARD_INSERTED)
	{
		status |= SDI_STATUS_CARD_INSERTED;
		if ((present & SDHC_PS_WRITE_PROTECT) == 0)
			status |= SDI_STATUS_CARD_LOCKED;
		if (state->CardInitialized)
			status |= SDI_STATUS_CARD_INITIALIZED;
		if (state->CardIsSdhc)
			status |= SDI_STATUS_CARD_SDHC;
	}
	else
	{
		state->CardInitialized = false;
		state->CardIsSdhc = false;
		state->CardRca = 0;
		status |= SDI_STATUS_CARD_REMOVED;
	}

	return status;
}
