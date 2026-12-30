/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usb_device - a usb device for the tests of OH1

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>
#include <usb/usb.h>

#include "oh1/mock_ohci.h"
#include "oh1/usb_device.h"
#include "runtime/test.h"

#define RESET_FRAMES   10 // the time a device may need after a reset and after it got its address
#define ADDRESS_FRAMES 2

static u16 GetU16(const u8* data)
{
	return (u16)(data[0] | data[1] << 8);
}

void UsbDeviceStart(UsbDevice* device, const UsbDeviceType* type)
{
	memset(device, 0, sizeof(*device));
	device->Type = type;
}

void UsbDeviceReset(UsbDevice* device)
{
	device->Address = 0;
	device->ConfigurationValue = 0;
	device->Stage = UsbStageSetup;
	device->ReadyFrame = ControllerGetFrame() + RESET_FRAMES;
	memset(device->AlternateSettings, 0, sizeof(device->AlternateSettings));
	memset(device->In, 0, sizeof(device->In));
	memset(device->Out, 0, sizeof(device->Out));
}

void UsbDeviceSend(UsbDevice* device, u8 endpoint, const void* data, u32 length)
{
	UsbEndpoint* in = &device->In[endpoint & USB_ENDPOINT_NUMBER_MASK];

	CHECK(in->MaxPacketSize != 0 && in->MessageCount < USB_MAX_MESSAGES);
	in->Messages[in->MessageCount++] = (UsbMessage){ data, length };
}

void UsbDeviceFailRequest(UsbDevice* device, u16 request, UsbStage stage, UsbAnswer answer, u32 count)
{
	device->FailRequest = request;
	device->FailStage = stage;
	device->FailAnswer = answer;
	device->FailCount = count;
}

// ---- requests

static void Configure(UsbDevice* device, u8 value)
{
	const u8* end = device->Type->Configuration + device->Type->ConfigurationSize;

	device->ConfigurationValue = value;
	for (const u8* descriptor = device->Type->Configuration; descriptor < end && descriptor[0] != 0;
	     descriptor += descriptor[0])
	{
		if (descriptor[1] != USB_DT_ENDPOINT)
			continue;

		UsbEndpoint* endpoints = descriptor[2] & USB_DIR_IN ? device->In : device->Out;
		UsbEndpoint* endpoint = &endpoints[descriptor[2] & USB_ENDPOINT_NUMBER_MASK];
		if (endpoint->MaxPacketSize == 0)
			endpoint->MaxPacketSize = GetU16(&descriptor[4]);
		endpoint->Toggle = 0;
	}
}

static bool PrepareRequest(UsbDevice* device)
{
	const u8* request = device->Request;
	const UsbDeviceType* type = device->Type;

	device->Response = NULL;
	device->ResponseLength = 0;
	if ((request[0] & USB_TYPE_MASK) != USB_TYPE_STANDARD)
	{
		device->Response = device->VendorData;
		device->ResponseLength = device->VendorDataLength;
		return true;
	}

	switch (request[1])
	{
		case USB_REQ_SET_ADDRESS:
			return device->Address == 0 && GetU16(&request[2]) != 0;
		case USB_REQ_SET_INTERFACE:
			return request[0] == USB_RECIP_INTERFACE && request[4] < sizeof(device->AlternateSettings);
		case USB_REQ_SET_CONFIGURATION:
			return device->Address != 0 && request[2] == type->Configuration[5];
		case USB_REQ_CLEAR_FEATURE:
			return request[0] == USB_RECIP_ENDPOINT;
		case USB_REQ_GET_DESCRIPTOR:
			if (request[3] == USB_DT_DEVICE)
			{
				device->Response = type->Descriptor;
				device->ResponseLength = sizeof(type->Descriptor);
			}
			else if (request[3] == USB_DT_CONFIG)
			{
				device->Response = type->Configuration;
				device->ResponseLength = type->ConfigurationSize;
			}
			return request[0] == USB_DIR_IN && device->Response != NULL;
		default:
			return false;
	}
}

static void FinishRequest(UsbDevice* device)
{
	const u8* request = device->Request;

	device->Stage = UsbStageSetup;
	device->RequestCount++;
	if ((request[0] & USB_TYPE_MASK) != USB_TYPE_STANDARD)
		return;

	switch (request[1])
	{
		case USB_REQ_SET_ADDRESS:
			device->Address = request[2];
			device->ReadyFrame = ControllerGetFrame() + ADDRESS_FRAMES;
			break;
		case USB_REQ_SET_CONFIGURATION:
			Configure(device, request[2]);
			break;
		case USB_REQ_SET_INTERFACE:
			device->AlternateSettings[request[4]] = request[2];
			break;
		case USB_REQ_CLEAR_FEATURE: {
			UsbEndpoint* endpoints = request[4] & USB_DIR_IN ? device->In : device->Out;
			UsbEndpoint* endpoint = &endpoints[request[4] & USB_ENDPOINT_NUMBER_MASK];
			endpoint->IsHalted = false;
			endpoint->Toggle = 0;
			break;
		}
		default:
			break;
	}
}

static UsbAnswer GetRequestAnswer(UsbDevice* device, UsbStage stage)
{
	if (device->FailCount == 0 || device->FailStage != stage ||
	    (device->FailRequest != USB_ANY_REQUEST && device->FailRequest != device->Request[1]))
		return UsbAck;

	device->FailCount--;
	if (device->FailAnswer == UsbStall)
		device->Stage = UsbStageSetup;
	return device->FailAnswer;
}

// ---- packets

static UsbAnswer GetEndpointAnswer(UsbEndpoint* endpoint)
{
	if (endpoint->MaxPacketSize == 0)
		return UsbNoResponse;
	if (endpoint->FailCount != 0)
	{
		endpoint->FailCount--;
		endpoint->IsHalted |= endpoint->FailAnswer == UsbStall;
		return endpoint->FailAnswer;
	}
	return endpoint->IsHalted ? UsbStall : UsbAck;
}

UsbAnswer UsbDeviceSetupPacket(UsbDevice* device, const u8* request)
{
	if (ControllerGetFrame() < device->ReadyFrame)
		return UsbNoResponse;

	memcpy(device->Request, request, sizeof(device->Request));
	device->Stage = GetU16(&request[6]) == 0 ? UsbStageStatus : UsbStageData;
	device->Position = 0;
	device->Toggle = 1;
	device->RequestDataLength = 0;
	const UsbAnswer answer = GetRequestAnswer(device, UsbStageSetup);
	if (answer != UsbAck)
		return answer;

	// a setup packet is always accepted, the next one is not
	if (!PrepareRequest(device))
		UsbDeviceFailRequest(device, USB_ANY_REQUEST, device->Stage, UsbStall, 1);
	device->ResponseLength = Min(device->ResponseLength, GetU16(&request[6]));
	return UsbAck;
}

static UsbAnswer ControlOutPacket(UsbDevice* device, const u8* data, u32 length, u32 toggle)
{
	const bool isDataToDevice = (device->Request[0] & USB_DIR_IN) == 0;

	if (!isDataToDevice && length == 0 && device->Stage != UsbStageSetup)
		device->Stage = UsbStageStatus;

	const UsbAnswer answer = GetRequestAnswer(device, device->Stage);
	if (answer != UsbAck)
		return answer;

	if (device->Stage == UsbStageStatus)
	{
		CHECK(!isDataToDevice);
		CHECK_EQUAL(toggle, 1);
		FinishRequest(device);
		return UsbAck;
	}

	if (device->Stage != UsbStageData || !isDataToDevice || length > device->Type->Descriptor[7] ||
	    device->RequestDataLength + length > sizeof(device->RequestData))
		return UsbStall;

	CHECK_EQUAL(toggle, device->Toggle);
	device->Toggle ^= 1;
	memcpy(&device->RequestData[device->RequestDataLength], data, length);
	device->RequestDataLength += length;
	if (device->RequestDataLength == GetU16(&device->Request[6]))
		device->Stage = UsbStageStatus;
	return UsbAck;
}

static UsbAnswer ControlInPacket(UsbDevice* device, u8* data, u32* length, u32* toggle)
{
	const UsbAnswer answer = GetRequestAnswer(device, device->Stage);
	if (answer != UsbAck)
		return answer;

	*toggle = device->Toggle;
	if (device->Stage == UsbStageStatus)
	{
		CHECK((device->Request[0] & USB_DIR_IN) == 0 || GetU16(&device->Request[6]) == 0);
		*toggle = 1;
		*length = 0;
		FinishRequest(device);
		return UsbAck;
	}

	if (device->Stage != UsbStageData || (device->Request[0] & USB_DIR_IN) == 0)
		return UsbStall;

	*length = Min(Min(*length, device->Type->Descriptor[7]), device->ResponseLength - device->Position);
	memcpy(data, &device->Response[device->Position], *length);
	device->Position += *length;
	device->Toggle ^= 1;
	return UsbAck;
}

UsbAnswer UsbDeviceOutPacket(UsbDevice* device, u8 endpoint, const u8* data, u32 length, u32 toggle)
{
	UsbEndpoint* out = &device->Out[endpoint];

	if (ControllerGetFrame() < device->ReadyFrame)
		return UsbNoResponse;
	if (endpoint == 0)
		return ControlOutPacket(device, data, length, toggle);

	const UsbAnswer answer = GetEndpointAnswer(out);
	if (answer != UsbAck)
		return answer;

	CHECK(length <= out->MaxPacketSize);
	// a packet that was already received is accepted and forgotten
	if (toggle != out->Toggle)
		return UsbAck;

	CHECK(out->ReceivedLength + length <= sizeof(out->Received));
	memcpy(&out->Received[out->ReceivedLength], data, length);
	out->ReceivedLength += length;
	out->Toggle ^= 1;
	return UsbAck;
}

UsbAnswer UsbDeviceInPacket(UsbDevice* device, u8 endpoint, u8* data, u32* length, u32* toggle)
{
	UsbEndpoint* in = &device->In[endpoint];

	if (ControllerGetFrame() < device->ReadyFrame)
		return UsbNoResponse;
	if (endpoint == 0)
		return ControlInPacket(device, data, length, toggle);

	const UsbAnswer answer = GetEndpointAnswer(in);
	if (answer != UsbAck)
		return answer;
	in->LastFrame = ControllerGetFrame();
	if (in->MessageCount == 0)
		return UsbNak;

	const UsbMessage* message = &in->Messages[0];
	CHECK(*length >= in->MaxPacketSize);
	*length = Min(in->MaxPacketSize, message->Length - in->Position);
	*toggle = in->Toggle;
	memcpy(data, &message->Data[in->Position], *length);
	in->Position += *length;
	in->Toggle ^= 1;
	if (in->Position == message->Length)
	{
		in->Position = 0;
		in->MessageCount--;
		for (u32 index = 0; index < in->MessageCount; index++) in->Messages[index] = in->Messages[index + 1];
	}
	return UsbAck;
}
