/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	stm - State Transition Manager (/dev/stm/immediate & /dev/stm/eventhook) definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define STM_IMMEDIATE_PATH        "/dev/stm/immediate"
#define STM_EVENTHOOK_PATH        "/dev/stm/eventhook"

// Event masks returned via /dev/stm/eventhook (IOCTL_STM_EVENTHOOK)
#define STM_EVENT_POWER           0x00000800U
#define STM_EVENT_RESET           0x00020000U

// STM-specific error codes (matching IOS58 / libogc)
#define STM_EINVAL                (-0x2004)
#define STM_ENOTINIT              (-0x2100)
#define STM_ENOHANDLER            (-0x2101)

// /dev/stm/eventhook ioctls
#define IOCTL_STM_EVENTHOOK       0x1000U

// /dev/stm/immediate ioctls
#define IOCTL_STM_HOTRESET        0x2001U
#define IOCTL_STM_HOTRESET_FOR_PD 0x2002U
#define IOCTL_STM_SHUTDOWN        0x2003U
#define IOCTL_STM_IDLEMODE        0x2004U
#define IOCTL_STM_WAKEUP          0x2005U
#define IOCTL_STM_GET_IDLEMODE    0x3001U
#define IOCTL_STM_RELEASE_EH      0x3002U
#define IOCTL_STM_READ_DDR_REG    0x4001U
#define IOCTL_STM_VIDIMMING       0x5001U
#define IOCTL_STM_LEDFLASH        0x6001U
#define IOCTL_STM_LEDMODE         0x6002U
#define IOCTL_STM_READVER         0x7001U
#define IOCTL_STM_WRITEDMCU       0x8001U

// Bits of the configuration that comes with IOCTL_STM_IDLEMODE. The other ones stop clocks and the power of
// parts of Hollywood, STM ignores them
#define STM_IDLE_FAN_OFF          0x40000000U
#define STM_IDLE_BROADWAY_OFF     0x20000000U
#define STM_IDLE_SOLID_VIDEO      0x04000000U

// The registers that IOCTL_STM_VIDIMMING changes: HW_VIDIM and two unknown ones, at 0x20 and 0x28
#define STM_DIMMING_REGISTERS     3

// The bits that are set in the mask keep their value, the other ones come from Values
typedef struct
{
	u32 Values[STM_DIMMING_REGISTERS];
	u32 Unused;
	u32 KeepMasks[STM_DIMMING_REGISTERS];
} StmDimmingRequest;
CHECK_SIZE(StmDimmingRequest, 0x1C);
CHECK_OFFSET(StmDimmingRequest, 0x00, Values);
CHECK_OFFSET(StmDimmingRequest, 0x10, KeepMasks);

typedef struct
{
	u32 PreviousValues[STM_DIMMING_REGISTERS];
	u32 ChangedRegisters; // Bit n is set when the mask of register n did not keep everything
	u32 Unused[4];
} StmDimmingReply;
CHECK_SIZE(StmDimmingReply, 0x20);
CHECK_OFFSET(StmDimmingReply, 0x00, PreviousValues);
CHECK_OFFSET(StmDimmingReply, 0x0C, ChangedRegisters);

// Slot illumination modes for IOCTL_STM_LEDMODE
typedef enum
{
	STM_LED_OFF = 0,
	STM_LED_DIM = 1,
	STM_LED_BRIGHT = 2,
} StmLedMode;
