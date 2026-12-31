/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	wd - Wireless Driver Management (/dev/net/wd/command) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define WD_DEVICE_PATH          "/dev/net/wd/command"
#define WD_VERSION              0x00010000U

// /dev/net/wd/command ioctlv command numbers (WiiBrew / IOS58)
#define IOCTLV_WD_GET_MODE      0x1000U
#define IOCTLV_WD_SET_LINKSTATE 0x1001U
#define IOCTLV_WD_GET_LINKSTATE 0x1002U
#define IOCTLV_WD_GET_INFO      0x1003U
#define IOCTLV_WD_GET_VERSION   0x1004U
#define IOCTLV_WD_DISASSOC      0x1006U
#define IOCTLV_WD_MP_SEND_FRAME 0x1007U
#define IOCTLV_WD_SCAN          0x1009U
#define IOCTLV_WD_ASSOC         0x100AU

// WD operating modes (mode passed to IOS_Open)
#define WD_MODE_NONE            0U
#define WD_MODE_INFRASTRUCTURE  1U
#define WD_MODE_DS_DOWNLOAD     2U
#define WD_MODE_AOF             3U

// Info block returned by IOCTLV_WD_GET_INFO (0x90 bytes in IOS58)
typedef struct
{
	u8 MacAddress[6];
	u16 EnabledChannels;
	u16 LinkState;
	u16 Mode;
	u32 ChipId;
	u8 CountryCode[2];
	u8 Reserved[14];
} WdInfo;
CHECK_SIZE(WdInfo, 32);

// Scanned BSS descriptor returned by IOCTLV_WD_SCAN
typedef struct
{
	u8 Bssid[6];
	u8 Channel;
	u8 SsidLength;
	s8 Rssi;
	u8 Security;
	u8 Padding[2];
	char Ssid[32];
} WdBssInfo;
CHECK_SIZE(WdBssInfo, 44);
