/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	kd - WiiConnect24 (/dev/net/kd/request, /dev/net/kd/time) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define KD_REQUEST_PATH                   "/dev/net/kd/request"
#define KD_TIME_PATH                      "/dev/net/kd/time"

// /dev/net/kd/request ioctl numbers (IOS58)
#define IOCTL_KD_SUSPEND_SCHEDULER        0x01U
#define IOCTL_KD_TRY_SUSPEND_SCHEDULER    0x02U
#define IOCTL_KD_RESUME_SCHEDULER         0x03U
#define IOCTL_KD_GET_TIME_TRIGGERS        0x04U
#define IOCTL_KD_STARTUP_SOCKET           0x06U
#define IOCTL_KD_CLEANUP_SOCKET           0x07U
#define IOCTL_KD_GENERATE_USER_ID         0x0FU
#define IOCTL_KD_REGISTER_USER_ID         0x10U
#define IOCTL_KD_GET_SCHEDULER_STAT       0x1CU
#define IOCTL_KD_SHUTDOWN_EVENT           0x28U

// /dev/net/kd/time ioctl numbers (IOS58)
#define IOCTL_KD_GET_UTC_TIME             0x14U
#define IOCTL_KD_SET_UTC_TIME             0x15U
#define IOCTL_KD_UNDEF_16                 0x16U
#define IOCTL_KD_SET_RTC_COUNTER          0x17U

// KD / NWC24 return codes
#define KD_OK                             0
#define KD_ERR_INVALID                    (-3)
#define KD_ERR_UNSUPPORTED                (-9)
#define KD_ERR_NOT_READY                  (-30)

// Valid UTC timestamp bounds enforced by NWC24iSetUniversalTime
#define KD_UTC_MIN                        0x30DF3B00ULL
#define KD_UTC_MAX                        0xDFAEF080ULL

// Hollywood timer tick frequency (~1.8984375 MHz = 243 MHz / 128)
#define KD_TIMER_TICKS_PER_SEC            1898437U

// Packed 12-byte time response buffer returned by /dev/net/kd/time (0x14)
typedef struct __attribute__((packed))
{
	s32 RetVal;
	u64 UtcTime;
} KdTimeResponse;
CHECK_SIZE(KdTimeResponse, 12);
