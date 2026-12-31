/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usbv5 - IOS58 USB v5 (/dev/usb/ven & /dev/usb/hid) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define USBV5_VEN_PATH              "/dev/usb/ven"
#define USBV5_HID_PATH              "/dev/usb/hid"
#define USBV5_VERSION               0x00050001U

#define USBV5_MAX_DEVICES           32U
#define USBV5_HEADER_SIZE           64U

// IOS58 / libogc USBv5 ioctl / ioctlv command numbers
#define USBV5_IOCTL_GETVERSION      0U
#define USBV5_IOCTL_GETDEVICECHANGE 1U
#define USBV5_IOCTL_SHUTDOWN        2U
#define USBV5_IOCTL_GETDEVPARAMS    3U
#define USBV5_IOCTL_ATTACHFINISH    6U
#define USBV5_IOCTL_SETALTERNATE    7U
#define USBV5_IOCTL_SUSPEND_RESUME  16U
#define USBV5_IOCTL_CANCELENDPOINT  17U
#define USBV5_IOCTL_CTRLMSG         18U
#define USBV5_IOCTL_INTRMSG         19U
#define USBV5_IOCTL_ISOMSG          20U
#define USBV5_IOCTL_BULKMSG         21U

// Device entry returned by USBV5_IOCTL_GETDEVICECHANGE (12 bytes per entry)
typedef struct
{
	s32 DeviceId;
	u16 VendorId;
	u16 ProductId;
	u32 Token;
} UsbV5DeviceEntry;
CHECK_SIZE(UsbV5DeviceEntry, 12);

// Standard 64-byte command header passed in vector 0 of USBv5 ioctls/ioctlvs
typedef struct
{
	s32 DeviceId;
	u32 Unknown0;
	union
	{
		struct
		{
			u8 RequestType;
			u8 Request;
			u16 Value;
			u16 Index;
			u16 Length;
		} Control;
		struct
		{
			u32 Length;
			u8 Endpoint;
			u8 Padding[3];
		} Bulk;
		struct
		{
			u32 Length;
			u8 Endpoint;
			u8 Padding[3];
		} Intr;
		struct
		{
			u32 Resume;
			u32 Unknown;
		} Power;
		struct
		{
			u8 AlternateSetting;
			u8 Padding[7];
		} Alt;
		u32 Raw[14];
	};
} UsbV5RequestHeader;
CHECK_SIZE(UsbV5RequestHeader, 64);
