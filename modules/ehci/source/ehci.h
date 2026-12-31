/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ehci - USB 2.0 EHCI (/dev/usb/ehc) module internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ehci.h>
#include <ios/ipc.h>
#include <usb/ehci.h>
#include <usb/usb.h>

#ifdef EHCI_TEST_BUILD
extern u32 EhciMockRegs[];
extern u8 EhciMockDmaPool[];
#define EHCI_HW_BASE        ((u32)EhciMockRegs)
#define EHCI_PERIODIC_BASE  ((u32)EhciMockDmaPool)
#define EHCI_QH_POOL_BASE   ((u32)(EhciMockDmaPool + 0x1000U))
#define EHCI_QTD_POOL_BASE  ((u32)(EhciMockDmaPool + 0x1400U))
#define EHCI_SETUP_BUF_BASE ((u32)(EhciMockDmaPool + 0x1800U))
#else
#define EHCI_HW_BASE        EHCI_REG_BASE
// Uncached USB DMA memory inside 0x13870000..0x1389FFFF (OH0=0x13870000, OH1=0x13880000, EHCI=0x13888000)
#define EHCI_PERIODIC_BASE  0x13888000U
#define EHCI_QH_POOL_BASE   0x13889000U
#define EHCI_QTD_POOL_BASE  0x13889400U
#define EHCI_SETUP_BUF_BASE 0x13889800U
#endif

// EHCI operational register offsets (relative to EHCI_HW_BASE)
#define EHCI_REG_CAPLENVER  (EHCI_HW_BASE + 0x00U)
#define EHCI_REG_HCSPARAMS  (EHCI_HW_BASE + 0x04U)
#define EHCI_REG_USBCMD     (EHCI_HW_BASE + 0x10U)
#define EHCI_REG_USBSTS     (EHCI_HW_BASE + 0x14U)
#define EHCI_REG_USBINTR    (EHCI_HW_BASE + 0x18U)
#define EHCI_REG_CTRLDSSEG  (EHCI_HW_BASE + 0x20U)
#define EHCI_REG_PERIODIC   (EHCI_HW_BASE + 0x24U)
#define EHCI_REG_ASYNCLIST  (EHCI_HW_BASE + 0x28U)
#define EHCI_REG_CONFIGFLAG (EHCI_HW_BASE + 0x50U)
#define EHCI_REG_PORTSC(p)  (EHCI_HW_BASE + 0x54U + ((u32)(p) * 4U))
#define EHCI_REG_CHICKEN    (EHCI_HW_BASE + 0xCCU)

// USBCMD bits
#define EHCI_CMD_RUN        (1U << 0)
#define EHCI_CMD_RESET      (1U << 1)
#define EHCI_CMD_PSE        (1U << 4)
#define EHCI_CMD_ASE        (1U << 5)
#define EHCI_CMD_IAAD       (1U << 6)

// USBSTS / USBINTR bits
#define EHCI_STS_INT        (1U << 0)
#define EHCI_STS_ERR        (1U << 1)
#define EHCI_STS_PCD        (1U << 2)
#define EHCI_STS_HSE        (1U << 4)
#define EHCI_STS_IAA        (1U << 5)
#define EHCI_STS_HALTED     (1U << 12)
#define EHCI_STS_ASS        (1U << 15)

// PORTSC bits
#define EHCI_PORT_CCS       (1U << 0)  // Current Connect Status
#define EHCI_PORT_CSC       (1U << 1)  // Connect Status Change (W1C)
#define EHCI_PORT_PE        (1U << 2)  // Port Enabled
#define EHCI_PORT_PEC       (1U << 3)  // Port Enable/Disable Change (W1C)
#define EHCI_PORT_OCC       (1U << 5)  // Over-current Change (W1C)
#define EHCI_PORT_RESUME    (1U << 6)
#define EHCI_PORT_SUSPEND   (1U << 7)
#define EHCI_PORT_RESET     (1U << 8)
#define EHCI_PORT_LS_MASK   (3U << 10) // Line Status
#define EHCI_PORT_LS_KSTATE (1U << 10) // Low-speed device detected
#define EHCI_PORT_POWER     (1U << 12)
#define EHCI_PORT_OWNER     (1U << 13) // 1 = companion OHCI owns port
#define EHCI_PORT_W1C_BITS  (EHCI_PORT_CSC | EHCI_PORT_PEC | EHCI_PORT_OCC)

// EHCI 1.0 little-endian descriptor link / token bits
#define EHCI_LINK_TERMINATE 1U
#define EHCI_LINK_TYPE_QH   (1U << 1)

#define EHCI_QTD_STS_ACTIVE (1U << 7)
#define EHCI_QTD_STS_HALT   (1U << 6)
#define EHCI_QTD_STS_ERR    0x7CU

#define EHCI_QTD_PID_OUT    (0U << 8)
#define EHCI_QTD_PID_IN     (1U << 8)
#define EHCI_QTD_PID_SETUP  (2U << 8)
#define EHCI_QTD_CERR(n)    (((u32)(n) & 3U) << 10)
#define EHCI_QTD_IOC        (1U << 15)
#define EHCI_QTD_BYTES(n)   (((u32)(n) & 0x7FFFU) << 16)
#define EHCI_QTD_DT         (1U << 31)

// EHCI Queue Element Transfer Descriptor (qTD) - 32 bytes, 32-byte aligned, little-endian fields
typedef struct
{
	u32 NextQtd;
	u32 AltNextQtd;
	u32 Token;
	u32 Buffer[5];
} EhciQtd;
CHECK_SIZE(EhciQtd, 0x20);

// EHCI Queue Head (QH) - 48 hardware bytes padded to 64 bytes so every QH in an array is 32-byte aligned
typedef struct
{
	u32 HorizontalLink;
	u32 EpChar;
	u32 EpCap;
	u32 CurrentQtd;
	EhciQtd Overlay;
	u32 Padding[4];
} EhciQh;
CHECK_SIZE(EhciQh, 0x40);

// Internal sentinels & handles
#define EHCI_ROOT_HUB_FD 0x7FFF
#define EHCI_MSG_IRQ     ((void*)0x00000001U)

typedef struct
{
	bool Connected;
	bool Suspended;
	u8 Port;
	u8 Address;
	u8 InterfaceClass;
	u8 MaxPacket0;
	u16 VendorId;
	u16 ProductId;
	IpcMessage* RemovalHook;
} EhciDevice;

typedef struct
{
	s32 QueueId;
	s32 IrqQueueId;
	u8 PortCount;
	u8 NextAddress;
	EhciQh* AsyncHeadQh;
	EhciQh* WorkQh;
	EhciQh* IntrQh;
	EhciQtd* QtdPool;
	u8* SetupBuffer;
	EhciDevice Devices[EHCI_MAX_DEVICES];
} EhciState;

static inline u32 EhciSwap32(u32 v)
{
	return __builtin_bswap32(v);
}

static inline u16 EhciSwap16(u16 v)
{
	return __builtin_bswap16(v);
}

// Hardware layer
s32 EhciHardwareInit(EhciState* state);
void EhciScanPorts(EhciState* state);
s32 EhciControlTransfer(EhciState* state, u8 devAddr, u8 maxPacket, const u8 setup[8], void* data, u16 length);
s32 EhciBulkTransfer(EhciState* state, u8 devAddr, u8 endpoint, u16 maxPacket, void* data, u16 length);
s32 EhciInterruptTransfer(EhciState* state, u8 devAddr, u8 endpoint, u16 maxPacket, void* data, u16 length);
s32 EhciSuspendPort(EhciState* state, u8 port);
s32 EhciResumePort(EhciState* state, u8 port);
u32 EhciReadHubParams(void);
u32 EhciReadPortStatus(u8 port);
void EhciWritePortStatus(u8 port, u32 value);

// Module lifecycle & message processing (shared with armsim unit tests)
s32 EhciInit(EhciState* state, void** queueBuf, u32 queueLen, void** irqQueueBuf, u32 irqQueueLen);
void EhciProcessMessage(EhciState* state, void* rawMessage);
