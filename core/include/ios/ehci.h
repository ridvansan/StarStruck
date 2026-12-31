/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ehci - USB 2.0 EHCI (/dev/usb/ehc) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define EHCI_DEVICE_PATH          "/dev/usb/ehc"
#define EHCI_MAX_PORTS            4U
#define EHCI_MAX_DEVICES          8U

// USBv0 ioctl / ioctlv numbers (matching /dev/usb/oh0, /dev/usb/oh1, and /dev/usb/ehc)
#define EHCI_IOCTL_CTRLMSG        0x00U
#define EHCI_IOCTL_BLKMSG         0x01U
#define EHCI_IOCTL_INTRMSG        0x02U
#define EHCI_IOCTL_GETHUBSTATUS   0x05U
#define EHCI_IOCTL_SUSPENDDEV     0x06U
#define EHCI_IOCTL_RESUMEDEV      0x07U
#define EHCI_IOCTL_GETDEVLIST     0x0CU
#define EHCI_IOCTL_GETPORTSTATUS  0x10U
#define EHCI_IOCTL_SETPORTSTATUS  0x11U
#define EHCI_IOCTL_DEVREMOVALHOOK 0x1AU

// USBv0 error codes (matching modules/oh1)
#define EHCI_ERR_STALL            (-7004)
#define EHCI_ERR_IO               (-7008)

typedef struct
{
	u8 Unknown;
	u8 InterfaceClass;
	u16 VendorId;
	u16 ProductId;
	u16 Padding;
} EhciDeviceListEntry;
CHECK_SIZE(EhciDeviceListEntry, 8);
