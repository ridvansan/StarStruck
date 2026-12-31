/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ncd - Network Configuration Device (/dev/net/ncd/manage) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define NCD_DEVICE_PATH              "/dev/net/ncd/manage"
#define NCD_CONFIG_FILE_PATH         "/shared2/sys/net/02/config.dat"

// Wii /shared2/sys/net/02/config.dat total size (8-byte header + 3 * 2332-byte connection profiles)
#define NCD_CONFIG_SIZE              0x1B5CU
#define NCD_STATUS_BUFFER_SIZE       0x20U
#define NCD_MAC_ADDRESS_SIZE         6U

// /dev/net/ncd/manage ioctlv numbers (IOS58)
#define IOCTLV_NCD_LOCKWIRELESS      0x01U
#define IOCTLV_NCD_UNLOCKWIRELESS    0x02U
#define IOCTLV_NCD_GETIFCONFIG       0x03U
#define IOCTLV_NCD_SETIPCONFIG       0x04U
#define IOCTLV_NCD_READCONFIG        0x05U
#define IOCTLV_NCD_WRITECONFIG       0x06U
#define IOCTLV_NCD_GETLINKSTATUS     0x07U
#define IOCTLV_NCD_GETWIRELESSMAC    0x08U

// NCD return / status codes
#define NCD_SUCCESS                  0
#define NCD_ERR_INVALID              (-3)
#define NCD_ERR_LOCKED               (-6)
#define NCD_ERR_FS                   (-8)

// Link status values returned by IOCTLV_NCD_GETLINKSTATUS
#define NCD_LINK_NONE                0U
#define NCD_LINK_WIRED               1U
#define NCD_LINK_WIRELESS            2U

// Header at offset 0 of /shared2/sys/net/02/config.dat
typedef struct
{
	u32 Version;
	u8 SelectedConnection;
	u8 LinkTimeout;
	u8 Padding[2];
} NcdConfigHeader;
CHECK_SIZE(NcdConfigHeader, 8);
