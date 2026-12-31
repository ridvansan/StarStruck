/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	wl - Broadcom BCM4318 SDIO1 Wi-Fi Driver (/dev/wl0) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define WL_DEVICE_PATH        "/dev/wl0"
#define WL_BCM4318_CHIP_ID    0x4318U
#define WL_MAX_SSID_LEN       32U
#define WL_MAX_FRAME_SIZE     1536U

// /dev/wl0 ioctl / ioctlv command numbers
#define IOCTL_WL_INIT         0x01U
#define IOCTL_WL_READ_REG     0x02U
#define IOCTL_WL_WRITE_REG    0x03U
#define IOCTL_WL_GET_MAC      0x04U
#define IOCTL_WL_GET_STATUS   0x05U
#define IOCTL_WL_SET_CHANNEL  0x06U
#define IOCTL_WL_ASSOC        0x07U
#define IOCTL_WL_DISASSOC     0x08U
#define IOCTLV_WL_SEND_FRAME  0x09U
#define IOCTLV_WL_RECV_FRAME  0x0AU

typedef struct
{
	u32 Function;
	u32 Address;
	u32 Value;
} WlRegRequest;
CHECK_SIZE(WlRegRequest, 12);

typedef struct
{
	u32 Initialized;
	u32 ChipId;
	u32 Rca;
	u32 LinkUp;
	u32 Channel;
	s32 Rssi;
	u32 TxFrames;
	u32 RxFrames;
} WlStatus;
CHECK_SIZE(WlStatus, 32);

typedef struct
{
	u8 Bssid[6];
	u8 Channel;
	u8 SsidLength;
	char Ssid[WL_MAX_SSID_LEN];
} WlAssocRequest;
CHECK_SIZE(WlAssocRequest, 40);
