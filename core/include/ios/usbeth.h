/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usbeth - Wii USB LAN Adapter ASIX AX88772 (/dev/net/usbeth/top) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define USBETH_DEVICE_PATH        "/dev/net/usbeth/top"
#define USBETH_AX88772_VID        0x0B95U
#define USBETH_AX88772_PID        0x7720U
#define USBETH_MAX_FRAME_SIZE     1518U

// /dev/net/usbeth/top ioctl / ioctlv command numbers
#define IOCTL_USBETH_INIT         0x01U
#define IOCTL_USBETH_GETMAC       0x02U
#define IOCTL_USBETH_GETLINK      0x03U
#define IOCTL_USBETH_SHUTDOWN     0x04U
#define IOCTLV_USBETH_SEND_FRAME  0x05U
#define IOCTLV_USBETH_RECV_FRAME  0x06U

// ASIX AX88772 vendor-specific USB control requests
#define AX_CMD_SET_SW_MII         0x06U
#define AX_CMD_READ_MII_REG       0x07U
#define AX_CMD_SET_HW_MII         0x0AU
#define AX_CMD_WRITE_RX_CTL       0x10U
#define AX_CMD_READ_NODE_ID       0x13U
#define AX_CMD_WRITE_MEDIUM_MODE  0x1BU
#define AX_CMD_WRITE_GPIOS        0x1FU
#define AX_CMD_SW_RESET           0x20U
#define AX_CMD_SW_PHY_SELECT      0x22U

#define AX_EP_BULK_IN             0x82U
#define AX_EP_BULK_OUT            0x03U
#define AX_MII_BMSR               0x01U
#define AX_BMSR_LINK_UP           0x0004U
