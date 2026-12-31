/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usbv5 - IOS58 USB v5 (/dev/usb/ven & /dev/usb/hid) internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ehci.h>
#include <ios/ipc.h>
#include <ios/usbv5.h>
#include <usb/usb.h>

#define USBV5_FD_VEN 1
#define USBV5_FD_HID 2

typedef enum
{
	UsbHostEhci = 0,
	UsbHostOh0 = 1,
} UsbV5HostKind;

typedef struct
{
	bool Present;
	bool Resumed;
	bool IsHid;
	UsbV5HostKind Host;
	s32 DeviceId;
	s32 HostFd;
	u16 VendorId;
	u16 ProductId;
	u8 InterfaceClass;
	u8 AlternateSetting;
} UsbV5Device;

typedef struct
{
	bool DeviceChangeDirty;
	bool ShutDown;
	IpcMessage* PendingChangeMsg;
} UsbV5EndpointState;

typedef struct
{
	s32 QueueId;
	s32 NextDeviceId;
	UsbV5EndpointState Ven;
	UsbV5EndpointState Hid;
	UsbV5Device Devices[USBV5_MAX_DEVICES];
} UsbV5State;

s32 UsbV5Init(UsbV5State* state, void** queueBuf, u32 queueLen);
void UsbV5RefreshDevices(UsbV5State* state);
void UsbV5ProcessMessage(UsbV5State* state, IpcMessage* message);
