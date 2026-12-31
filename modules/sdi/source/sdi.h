/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	sdi - SD Host Controller Interface (/dev/sdio/slot0) module internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>
#include <ios/sdi.h>

// PID 0x07 maps SDHC slot 0 hardware registers at 0x0D070000..0x0D07FFFF.
#ifdef SDI_TEST_BUILD
extern u32 SdiMockRegs[];
#define SDI_HW_BASE ((u32)SdiMockRegs)
#else
#define SDI_HW_BASE 0x0D070000U
#endif

// Standard SDHCI register offsets (accessed via 32-bit aligned lane helpers)
#define SDHC_REG_DMA_ADDR          0x00U
#define SDHC_REG_BLOCK_SIZE        0x04U
#define SDHC_REG_BLOCK_COUNT       0x06U
#define SDHC_REG_ARGUMENT          0x08U
#define SDHC_REG_TRANSFER_MODE     0x0CU
#define SDHC_REG_COMMAND           0x0EU
#define SDHC_REG_RESPONSE0         0x10U
#define SDHC_REG_RESPONSE1         0x14U
#define SDHC_REG_RESPONSE2         0x18U
#define SDHC_REG_RESPONSE3         0x1CU
#define SDHC_REG_PRESENT_STATE     0x24U
#define SDHC_REG_HOST_CTL          0x28U
#define SDHC_REG_POWER_CTL         0x29U
#define SDHC_REG_CLOCK_CTL         0x2CU
#define SDHC_REG_TIMEOUT_CTL       0x2EU
#define SDHC_REG_SOFTWARE_RESET    0x2FU
#define SDHC_REG_NINTR_STATUS      0x30U
#define SDHC_REG_EINTR_STATUS      0x32U
#define SDHC_REG_NINTR_STATUS_EN   0x34U
#define SDHC_REG_EINTR_STATUS_EN   0x36U
#define SDHC_REG_NINTR_SIGNAL_EN   0x38U
#define SDHC_REG_EINTR_SIGNAL_EN   0x3AU
#define SDHC_REG_CAPABILITIES      0x40U

// Transfer mode flags
#define SDHC_TM_DMA_ENABLE         (1U << 0)
#define SDHC_TM_BLOCK_COUNT_ENABLE (1U << 1)
#define SDHC_TM_AUTO_CMD12_ENABLE  (1U << 2)
#define SDHC_TM_READ_MODE          (1U << 4)
#define SDHC_TM_MULTI_BLOCK        (1U << 5)

// Command register flags
#define SDHC_CMD_RESP_NONE         0U
#define SDHC_CMD_RESP_136          1U
#define SDHC_CMD_RESP_48           2U
#define SDHC_CMD_RESP_48_BUSY      3U
#define SDHC_CMD_CRC_CHECK         (1U << 3)
#define SDHC_CMD_INDEX_CHECK       (1U << 4)
#define SDHC_CMD_DATA_PRESENT      (1U << 5)

// Present state bits
#define SDHC_PS_CMD_INHIBIT        (1U << 0)
#define SDHC_PS_DAT_INHIBIT        (1U << 1)
#define SDHC_PS_CARD_INSERTED      (1U << 16)
#define SDHC_PS_WRITE_PROTECT      (1U << 19)

// Host / Power / Clock / Reset bits
#define SDHC_HCTL_4BIT_MODE        (1U << 1)
#define SDHC_PCTL_BUS_POWER        (1U << 0)
#define SDHC_PCTL_3_3V             (7U << 1)
#define SDHC_CCTL_INTCLK_EN        (1U << 0)
#define SDHC_CCTL_INTCLK_STABLE    (1U << 1)
#define SDHC_CCTL_SDCLK_EN         (1U << 2)
#define SDHC_SWRESET_ALL           (1U << 0)
#define SDHC_SWRESET_CMD           (1U << 1)
#define SDHC_SWRESET_DAT           (1U << 2)

// Interrupt status bits
#define SDHC_NINTR_CMD_COMPLETE    (1U << 0)
#define SDHC_NINTR_XFER_COMPLETE   (1U << 1)
#define SDHC_NINTR_DMA_INT         (1U << 3)
#define SDHC_NINTR_CARD_INSERT     (1U << 6)
#define SDHC_NINTR_CARD_REMOVE     (1U << 7)
#define SDHC_NINTR_ERROR           (1U << 15)
#define SDHC_EINTR_MASK            0xFFFF0000U // The error status, when it is read together with the normal one

// SD standard commands used during ResetCard
#define SD_CMD_GO_IDLE_STATE       0U
#define SD_CMD_ALL_SEND_CID        2U
#define SD_CMD_SEND_RELATIVE_ADDR  3U
#define SD_CMD_SWITCH_FUNC         6U
#define SD_CMD_SEND_IF_COND        8U
#define SD_CMD_READ_SINGLE_BLOCK   17U
#define SD_CMD_READ_MULTIPLE_BLOCK 18U
#define SD_CMD_WRITE_SINGLE_BLOCK  24U
#define SD_CMD_WRITE_MULTI_BLOCK   25U
#define SD_CMD_APP_CMD             55U
#define SD_ACMD_SEND_OP_COND       41U
#define SD_ACMD_SEND_SCR           51U

#define SDI_MSG_IRQ                ((void*)0x00000001U)
#define SDI_FD_SLOT0               1

typedef struct
{
	s32 QueueId;
	s32 IrqQueueId;
	u16 CardRca;
	u32 CardOcr;
	bool CardInitialized;
	bool CardIsSdhc;
} SdiState;

// Hardware register & SDHC transport helpers
u8 SdiRead8(u32 reg);
u16 SdiRead16(u32 reg);
u32 SdiRead32(u32 reg);
void SdiWrite8(u32 reg, u8 val);
void SdiWrite16(u32 reg, u16 val);
void SdiWrite32(u32 reg, u32 val);

void SdiHardwareInit(SdiState* state);
s32 SdiSetClock(u32 divider);
s32 SdiResetCard(SdiState* state, u32* outRca);
u32 SdiGetStatus(SdiState* state);
s32 SdiSendCommand(SdiState* state, const SdiCommandRequest* cmd, void* dataBuf, u32 dataLen, u32* respOut);

// Module lifecycle & message processing (shared with armsim tests)
s32 SdiInit(SdiState* state, void** queueBuf, u32 queueLen, void** irqQueueBuf, u32 irqQueueLen);
void SdiProcessMessage(SdiState* state, void* rawMessage);
