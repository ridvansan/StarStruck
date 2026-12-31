/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	wl - Broadcom BCM4318 SDIO1 Wi-Fi Driver (/dev/wl0) internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>
#include <ios/wl.h>

// PID 0x0B maps physical 0x0D080000..0x0D08FFFF (SDIO1 / Broadcom Wi-Fi)
#ifdef WL_TEST_BUILD
extern u32 WlMockRegs[];
#define WL_SDIO_BASE ((u32)WlMockRegs)
#else
#define WL_SDIO_BASE 0x0D080000U
#endif

// Standard SDHCI register offsets on Hollywood SDIO1
#define WL_REG_DMA_ADDR        0x00U
#define WL_REG_BLOCK_SIZE      0x04U
#define WL_REG_BLOCK_COUNT     0x06U
#define WL_REG_ARGUMENT        0x08U
#define WL_REG_TRANSFER_MODE   0x0CU
#define WL_REG_COMMAND         0x0EU
#define WL_REG_RESPONSE0       0x10U
#define WL_REG_PRESENT_STATE   0x24U
#define WL_REG_HOST_CTL        0x28U
#define WL_REG_POWER_CTL       0x29U
#define WL_REG_CLOCK_CTL       0x2CU
#define WL_REG_TIMEOUT_CTL     0x2EU
#define WL_REG_SOFTWARE_RESET  0x2FU
#define WL_REG_NINTR_STATUS    0x30U
#define WL_REG_EINTR_STATUS    0x32U
#define WL_REG_NINTR_STATUS_EN 0x34U
#define WL_REG_EINTR_STATUS_EN 0x36U
#define WL_REG_NINTR_SIGNAL_EN 0x38U
#define WL_REG_EINTR_SIGNAL_EN 0x3AU

// SDHCI status / command bits
#define WL_NINTR_CMD_COMPLETE  (1U << 0)
#define WL_NINTR_XFER_COMPLETE (1U << 1)
#define WL_NINTR_ERROR         (1U << 15)
#define WL_EINTR_MASK          0xFFFF0000U // The error status, when it is read together with the normal one
#define WL_SW_RESET_ALL        0x01U
#define WL_SW_RESET_CMD        0x02U
#define WL_SW_RESET_DATA       0x04U
#define WL_CLK_INT_EN          (1U << 0)
#define WL_CLK_INT_STABLE      (1U << 1)
#define WL_CLK_SD_EN           (1U << 2)
#define WL_PWR_ON              0x01U
#define WL_PWR_33V             (7U << 1)
#define WL_HOST_4BIT           (1U << 1)
#define WL_XFER_DMA_EN         (1U << 0)
#define WL_XFER_READ           (1U << 4)
#define WL_CMD_RESP_48         (2U << 0)
#define WL_CMD_DATA_PRESENT    (1U << 5)

// SDIO commands & CCCR addresses
#define SDIO_CMD_SEND_OP_COND  5U
#define SDIO_CMD_SEND_REL_ADDR 3U
#define SDIO_CMD_SELECT_CARD   7U
#define SDIO_CMD_IO_RW_DIRECT  52U
#define SDIO_CMD_IO_RW_EXT     53U

#define SDIO_CCCR_REV          0x00U
#define SDIO_CCCR_IO_ENABLE    0x02U
#define SDIO_CCCR_IO_READY     0x03U
#define SDIO_CCCR_BUS_IF       0x07U
#define BCM_FN1_CHIPID_LO      0x0000U
#define BCM_FN1_CHIPID_HI      0x0001U
#define BCM_FN2_FIFO_ADDR      0x0000U

#define WL_FD_HANDLE           1
#define WL_MSG_IRQ             ((void*)0x00000001U)

typedef struct
{
	s32 QueueId;
	s32 IrqQueueId;
	bool Initialized;
	bool LinkUp;
	u32 ChipId;
	u32 Rca;
	u32 Channel;
	s32 Rssi;
	u32 TxFrames;
	u32 RxFrames;
	u8 MacAddr[6];
	u8 AssocBssid[6];
	char AssocSsid[WL_MAX_SSID_LEN + 1];
} WlState;

// Hardware layer (SDIO1 0x0D080000)
s32 WlHardwareInit(WlState* state);
s32 WlSdioReadByte(WlState* state, u8 func, u32 addr, u8* outVal);
s32 WlSdioWriteByte(WlState* state, u8 func, u32 addr, u8 val);
s32 WlSdioTransferExtended(WlState* state, u8 func, u32 addr, bool isWrite, void* buf, u32 len);

// Module lifecycle
s32 WlInit(WlState* state, void** queueBuf, u32 queueLen, void** irqQueueBuf, u32 irqQueueLen);
void WlProcessMessage(WlState* state, IpcMessage* message);
