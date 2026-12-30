/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usb_device - a usb device for the tests of OH1

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#define USB_MAX_MESSAGES 0x10

// what a device answers to a packet
typedef enum
{
	UsbAck,
	UsbNak, // it is not ready, the controller tries again
	UsbStall,
	UsbNoResponse,
	UsbBrokenPacket, // the checksum is wrong
} UsbAnswer;

typedef struct
{
	u8 Descriptor[18];
	const u8* Configuration; // all descriptors
	u16 ConfigurationSize;
	bool IsLowSpeed;
} UsbDeviceType;

typedef struct
{
	const u8* Data;
	u32 Length;
} UsbMessage;

typedef struct
{
	u16 MaxPacketSize; // 0 when the endpoint does not exist
	u8 Toggle;
	bool IsHalted;
	u32 LastFrame; // the last time the controller asked for data

	// in: every message ends with a packet that is not full
	UsbMessage Messages[USB_MAX_MESSAGES];
	u32 MessageCount;
	u32 Position;
	// out: everything that was received
	u8 Received[0x3000];
	u32 ReceivedLength;

	// the next packets get this answer
	UsbAnswer FailAnswer;
	u32 FailCount;
} UsbEndpoint;

typedef enum
{
	UsbStageSetup,
	UsbStageData,
	UsbStageStatus,
} UsbStage;

typedef struct
{
	const UsbDeviceType* Type;
	u8 Address;
	u8 ConfigurationValue;
	u8 AlternateSettings[8];
	u32 ReadyFrame; // it does not answer before this frame
	UsbEndpoint In[16];
	UsbEndpoint Out[16];

	// the control endpoint
	UsbStage Stage;
	u8 Request[8];
	const u8* Response;
	u32 ResponseLength;
	u32 Position;
	u32 Toggle;
	u32 RequestCount; // requests that were completed
	// the data of the last request to the device
	u8 RequestData[0x2000];
	u32 RequestDataLength;
	// the answer to vendor requests
	const u8* VendorData;
	u32 VendorDataLength;

	// this stage of the next control transfers fails. Only for the given request, unless that is USB_ANY_REQUEST
	UsbStage FailStage;
	UsbAnswer FailAnswer;
	u32 FailCount;
	u16 FailRequest;
} UsbDevice;

#define USB_ANY_REQUEST 0x100
#define USB_ALWAYS      ((u32) - 1)

static inline u32 Min(u32 first, u32 second)
{
	return first < second ? first : second;
}

void UsbDeviceStart(UsbDevice* device, const UsbDeviceType* type);
void UsbDeviceReset(UsbDevice* device);
void UsbDeviceSend(UsbDevice* device, u8 endpoint, const void* data, u32 length);
void UsbDeviceFailRequest(UsbDevice* device, u16 request, UsbStage stage, UsbAnswer answer, u32 count);

// one packet each. The length of an in packet is the maximum of the controller, and the real length afterwards
UsbAnswer UsbDeviceSetupPacket(UsbDevice* device, const u8* request);
UsbAnswer UsbDeviceOutPacket(UsbDevice* device, u8 endpoint, const u8* data, u32 length, u32 toggle);
UsbAnswer UsbDeviceInPacket(UsbDevice* device, u8 endpoint, u8* data, u32* length, u32* toggle);
