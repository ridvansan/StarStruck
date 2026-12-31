/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	sdi - SD Host Controller Interface (/dev/sdio/slot0) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define SDI_SLOT0_PATH             "/dev/sdio/slot0"

// /dev/sdio/slot0 ioctl / ioctlv numbers (matching IOS58 & libogc wiisd)
#define IOCTL_SDI_WRITEHCR         0x01U
#define IOCTL_SDI_READHCR          0x02U
#define IOCTL_SDI_RESETCARD        0x04U
#define IOCTL_SDI_SETCLK           0x06U
#define IOCTL_SDI_SENDCMD          0x07U
#define IOCTL_SDI_SETBUSWIDTH      0x09U
#define IOCTL_SDI_GETSTATUS        0x0BU
#define IOCTL_SDI_GETOCR           0x0CU

// Card status bitmask returned by IOCTL_SDI_GETSTATUS
#define SDI_STATUS_CARD_INSERTED   0x00000001U
#define SDI_STATUS_CARD_REMOVED    0x00000002U
#define SDI_STATUS_CARD_LOCKED     0x00000004U
#define SDI_STATUS_CARD_INITIALIZED 0x00010000U
#define SDI_STATUS_CARD_SDHC       0x00100000U

// Response types in SdiCommand.ResponseType (matching libogc SDIO_RESPONSE_*)
#define SDI_RESPONSE_NONE          0U
#define SDI_RESPONSE_R1            1U
#define SDI_RESPONSE_R1B           2U
#define SDI_RESPONSE_R2            3U
#define SDI_RESPONSE_R3            4U
#define SDI_RESPONSE_R4            5U
#define SDI_RESPONSE_R5            6U
#define SDI_RESPONSE_R6            7U

// Command types in SdiCommand.CommandType
#define SDI_CMDTYPE_BC             1U
#define SDI_CMDTYPE_BCR            2U
#define SDI_CMDTYPE_AC             3U
#define SDI_CMDTYPE_ADTC           4U

// Parameter struct for IOCTL_SDI_WRITEHCR / IOCTL_SDI_READHCR (24 bytes)
typedef struct
{
	u32 Register;
	u32 Unknown0;
	u32 Unknown1;
	u32 Width;
	u32 Value;
	u32 Unknown2;
} SdiHcrRequest;
CHECK_SIZE(SdiHcrRequest, 0x18);

// Parameter struct for IOCTL_SDI_SENDCMD (36 bytes)
typedef struct
{
	u32 Command;
	u32 CommandType;
	u32 ResponseType;
	u32 Argument;
	u32 BlockCount;
	u32 BlockSize;
	u32 DataAddress;
	u32 IsDma;
	u32 Padding;
} SdiCommandRequest;
CHECK_SIZE(SdiCommandRequest, 0x24);
