/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	di - Disc Interface (/dev/di) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define DI_DEVICE_PATH                "/dev/di"

// IOS58 /dev/di return codes
#define DI_RESULT_OK                  1
#define DI_RESULT_DRIVE_ERROR         2
#define DI_RESULT_COVER_CLOSED        4
#define DI_RESULT_BREAK               8
#define DI_RESULT_TIMEOUT             0x10
#define DI_RESULT_SECURITY            0x20
#define DI_RESULT_INVALID             0x20
#define DI_RESULT_VERIFY_ERROR        0x40 // ES did not accept the partition
#define DI_RESULT_BAD_ARGUMENT        0x80

// /dev/di cover status values returned by IOCTL_DI_GETCOVERSTATUS
#define DI_COVER_STATUS_OPEN          0x01U
#define DI_COVER_STATUS_CLOSED        0x02U

// /dev/di ioctl / ioctlv command numbers
#define IOCTL_DI_INQUIRY              0x12U
#define IOCTL_DI_READDISKID           0x70U
#define IOCTL_DI_READ                 0x71U
#define IOCTL_DI_WAITFORCOVERCLOSE    0x79U
#define IOCTL_DI_GETCOVERREG          0x7AU
#define IOCTL_DI_NOTIFYRESET          0x7EU
#define IOCTL_DI_MASKCOVERINT         0x85U
#define IOCTL_DI_CLEARCOVERINT        0x86U
#define IOCTL_DI_GETCOVERSTATUS       0x88U
#define IOCTL_DI_UNMASKCOVERINT       0x89U
#define IOCTL_DI_RESET                0x8AU
#define IOCTL_DI_OPENPARTITION        0x8BU
#define IOCTL_DI_CLOSEPARTITION       0x8CU
#define IOCTL_DI_UNENCRYPTEDREAD      0x8DU
#define IOCTL_DI_ENABLEDVDVIDEO       0x8EU
#define IOCTL_DI_GETSTATUSREG         0x95U
#define IOCTL_DI_REQUESTERROR         0xE0U
#define IOCTL_DI_STOPMOTOR            0xE3U
#define IOCTL_DI_AUDIOBUFFERCONFIG    0xE4U

// Wii disc cluster layout (32 KiB raw = 1 KiB hashes + 31 KiB user data)
#define DI_CLUSTER_RAW_SIZE           0x8000U
#define DI_CLUSTER_HASH_SIZE          0x0400U
#define DI_CLUSTER_DATA_SIZE          0x7C00U
#define DI_COMMAND_BUFFER_SIZE        0x20U
