/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	di - Disc Interface (/dev/di) module internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/di.h>
#include <ios/iosc.h>
#include <ios/ipc.h>

// PID 0x03 maps physical 0x0D806000..0x0D806FFF at virtual 0x0D006000..0x0D006FFF.
#ifdef DI_TEST_BUILD
extern u32 DiMockRegs[];
#define DI_HW_BASE ((u32)DiMockRegs)
#else
#define DI_HW_BASE 0x0D006000U
#endif

// Hollywood Drive Interface registers (32-bit big-endian)
#define DI_REG_SR          (DI_HW_BASE + 0x00U)
#define DI_REG_CVR         (DI_HW_BASE + 0x04U)
#define DI_REG_CMDBUF0     (DI_HW_BASE + 0x08U)
#define DI_REG_CMDBUF1     (DI_HW_BASE + 0x0CU)
#define DI_REG_CMDBUF2     (DI_HW_BASE + 0x10U)
#define DI_REG_MAR         (DI_HW_BASE + 0x14U)
#define DI_REG_LENGTH      (DI_HW_BASE + 0x18U)
#define DI_REG_CR          (DI_HW_BASE + 0x1CU)
#define DI_REG_IMMBUF      (DI_HW_BASE + 0x20U)
#define DI_REG_CFG         (DI_HW_BASE + 0x24U)

// DISR bits
#define DISR_BRKINT        (1U << 6)
#define DISR_BRKINTMASK    (1U << 5)
#define DISR_TCINT         (1U << 4)
#define DISR_TCINTMASK     (1U << 3)
#define DISR_DEINT         (1U << 2)
#define DISR_DEINTMASK     (1U << 1)
#define DISR_BRK           (1U << 0)

// DICVR bits
#define DICVR_CVRINT       (1U << 2)
#define DICVR_CVRINTMASK   (1U << 1)
#define DICVR_CVR          (1U << 0) // 1 = cover open, 0 = cover closed

// DICR bits
#define DICR_RW            (1U << 2) // 0 = read from drive, 1 = write to drive
#define DICR_DMA           (1U << 1) // 1 = DMA transfer, 0 = immediate
#define DICR_TSTART        (1U << 0) // 1 = start transfer

// Drive low-level command opcodes written to DICMDBUF0
#define DI_CMD_INQUIRY     0x12000000U
#define DI_CMD_READ        0xA8000000U
#define DI_CMD_READ_DISKID 0xA8000040U
#define DI_CMD_REQ_ERROR   0xE0000000U
#define DI_CMD_STOP_MOTOR  0xE3000000U
#define DI_CMD_AUDIO_CFG   0xE4000000U

// ES DIVerify ioctlv command on /dev/es
#define ES_DEVICE_PATH     "/dev/es"
#define ES_IOCTLV_DIVERIFY 0x1CU

// Wii partition header / metadata buffer sizes
#define DI_TICKET_SIZE     0x2A4U
#define DI_TICKET_BUF_SIZE 0x2C0U
#define DI_MAX_TMD_SIZE    0x1000U
#define DI_MAX_CERT_SIZE   0x1000U

// The hash table of a partition does not fit in the memory of the module, it is used in parts
#define DI_H3_TABLE_SIZE   0x18000U
#define DI_H3_WINDOW_SIZE  0x7800U // Whole hashes, and whole blocks for the hash engine
#define DI_H3_WINDOWS      4U
#define DI_H3_NO_WINDOW    0xFFFFFFFFU

// 12 microseconds, rounded up to whole ticks of the timer (243 MHz / 128)
#define DI_RESET_TICKS     24U

// Internal message sentinels
#define DI_MSG_IRQ         ((void*)0x00000001U)
#define DI_MSG_TIMEOUT     ((void*)0x00000002U)

#define DI_FD_HANDLE       1

typedef struct
{
	s32 QueueId;
	s32 IrqQueueId;
	bool SpinupEnabled;
	bool PartitionOpen;
	bool ClusterCacheValid;
	u32 CachedClusterIndex;
	u64 PartitionOffset;
	u64 H3Offset;
	u64 DataOffset;
	u64 DataSize;
	u32 TitleKeyHandle;
	u32 H3CachedWindow;
	FinalShaHash H3WindowHashes[DI_H3_WINDOWS]; // Of the table that ES confirmed
	IpcMessage* CoverCloseWaitMsg;
	u32 LastError;
} DiState;

// Hardware layer
void DiHardwareInit(DiState* state);
s32 DiWaitForTransfer(DiState* state);
s32 DiExecuteImmediate(DiState* state, u32 cmd0, u32 cmd1, u32 cmd2, u32* immOut);
s32 DiExecuteDmaRead(DiState* state, u32 cmd0, u32 cmd1, u32 cmd2, void* dst, u32 length);
u32 DiReadCoverRegister(void);
u32 DiReadStatusRegister(void);
void DiResetStatus(void);
void DiClearCoverInterrupt(void);
void DiMaskCoverInterrupt(void);
void DiUnmaskCoverInterrupt(void);
void DiResetDrive(DiState* state, bool spinup);

// Module lifecycle & message processing (shared with armsim unit tests)
s32 DiInit(DiState* state, void** queueBuf, u32 queueLen, void** irqQueueBuf, u32 irqQueueLen);
void DiProcessMessage(DiState* state, void* rawMessage);
