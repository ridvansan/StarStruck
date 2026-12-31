/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	stm - State Transition Manager module internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>
#include <ios/stm.h>

// PID 0x0E maps physical 0x0D800000..0x0D800FFF at virtual 0x0D000000..0x0D000FFF.
#ifdef STM_TEST_BUILD
extern u32 StmMockHwRegs[];
#define STM_HW_BASE ((u32)StmMockHwRegs)
#else
#define STM_HW_BASE 0x0D000000U
#endif

// Hollywood register offsets relative to STM_HW_BASE
#define STM_HW_VIDIM           (STM_HW_BASE + 0x01CU)
#define STM_HW_UNKNOWN20       (STM_HW_BASE + 0x020U)
#define STM_HW_VISOLID         (STM_HW_BASE + 0x024U)
#define STM_HW_UNKNOWN28       (STM_HW_BASE + 0x028U)
#define STM_HW_GPIO1BOUT       (STM_HW_BASE + 0x0C0U)
#define STM_HW_GPIO1BDIR       (STM_HW_BASE + 0x0C4U)
#define STM_HW_GPIO1BIN        (STM_HW_BASE + 0x0C8U)
#define STM_HW_GPIO1ENABLE     (STM_HW_BASE + 0x0DCU)
#define STM_HW_GPIO1OUT        (STM_HW_BASE + 0x0E0U)
#define STM_HW_GPIO1DIR        (STM_HW_BASE + 0x0E4U)
#define STM_HW_GPIO1IN         (STM_HW_BASE + 0x0E8U)
#define STM_HW_GPIO1INTLVL     (STM_HW_BASE + 0x0ECU)
#define STM_HW_GPIO1INTFLAG    (STM_HW_BASE + 0x0F0U)
#define STM_HW_GPIO1INTENABLE  (STM_HW_BASE + 0x0F4U)
#define STM_HW_GPIO1OWNER      (STM_HW_BASE + 0x0FCU)
#define STM_HW_CLOCKS          (STM_HW_BASE + 0x190U)
#define STM_HW_RESETS          (STM_HW_BASE + 0x194U)

// GPIO bit masks used by STM
#define STM_GP_POWER           0x00000001U
#define STM_GP_SHUTDOWN        0x00000002U
#define STM_GP_FAN             0x00000004U
#define STM_GP_DCDC            0x00000008U
#define STM_GP_SLOTLED         0x00000020U
#define STM_GP_SENSORBAR       0x00000100U

// HW_RESETS system reset bit (active low)
#define STM_RSTBINB            0x00000001U

// The value of HW_RESETS in idle mode: Broadway is held in reset, the parts IOS needs keep running
#define STM_IDLE_RESETS        0x038F3FCFU

// The value of HW_VISOLID in idle mode, a dark grey picture
#define STM_IDLE_VISOLID       0x80802001U

// Reported STM version for IOCTL_STM_READVER
#define STM_VERSION            0x00010000U

// Internal message sentinels posted to STM's main message queue
#define STM_MSG_IRQ_POWER      ((void*)0x00000001U)
#define STM_MSG_IRQ_RESET      ((void*)0x00000002U)
#define STM_MSG_LED_TIMER      ((void*)0x00000003U)

// Handle identifiers returned by IOS_OPEN
#define STM_FD_IMMEDIATE       1
#define STM_FD_EVENTHOOK       2

// LED timer periods (microseconds)
#define STM_LED_FLASH_PERIOD_US 250000U
#define STM_LED_PWM_TICK_US     2000U
#define STM_LED_PWM_STEPS       8U

typedef struct
{
	s32 QueueId;
	s32 LedTimerId;
	IpcMessage* EventHookMessage;
	u32 LedMode;
	u32 LedFlashPattern;
	u32 LedTickCount;
	bool IsIdle;
} StmState;

void StmHardwareInit(StmState* state);
void StmSetSlotLed(bool enabled);
bool StmGetSlotLed(void);
void StmApplyLedMode(StmState* state, u32 mode);
void StmApplyLedFlash(StmState* state, u32 pattern);
void StmHandleLedTimerTick(StmState* state);
void StmSetViDimming(const StmDimmingRequest* request, StmDimmingReply* reply);
void StmTriggerHotReset(void);
void StmTriggerShutdown(StmState* state);
void StmTriggerIdleMode(StmState* state, u32 config);
void StmTriggerWakeup(StmState* state);

s32 StmInit(StmState* state, void** queueBuffer, u32 queueLength);
void StmProcessMessage(StmState* state, void* rawMessage);
