/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	oh1_test - tests of OH1 with the real module, on a console where the usb controller is not real

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <string.h>
#include <usb/ohci.h>
#include <usb/usb.h>

#include "communications.h"
#include "deviceManagement.h"
#include "oh1/mock_ios.h"
#include "oh1/mock_ohci.h"
#include "oh1/test_devices.h"
#include "runtime/test.h"

#ifdef OHCI_TEST_OH0
#define REGISTERS         ((volatile OhciRegs*)0x0D058000)
#define EXPECTED_HCCA     0x13870000U
#define OHCI_TEST_NAME    "oh0"
#else
#define REGISTERS         ((volatile OhciRegs*)0x0D068000)
#define EXPECTED_HCCA     0x13880000U
#define OHCI_TEST_NAME    "oh1"
#endif
#define SETUP_SIZE        8 // it is part of the result of a control transfer
#define BUFFER_SIZE       0x2000
#define PAGE_SIZE         0x1000
#define CONTROLLER_BLOCKS 2 // the memory of the driver without a device

static UsbDevice Bluetooth, Keyboard, OtherDevice;
static u8 Pattern[BUFFER_SIZE] ALIGNED(PAGE_SIZE);
static u8 Buffer[BUFFER_SIZE] ALIGNED(PAGE_SIZE);

// ---- helpers

static void StartWithBluetooth(void)
{
	ControllerStart(2);
	UsbDeviceStart(&Bluetooth, &BluetoothType);
	ControllerConnect(0, &Bluetooth);
	Oh1Start();
}

// A driver without devices only has its own two blocks
static void StopWithoutDevices(void)
{
	for (u8 port = 0; port < CONTROLLER_MAX_PORTS; port++)
	{
		if (ControllerGetPortStatus(port) & RH_PS_CCS)
			ControllerDisconnect(port);
	}
	Oh1RunFrames(200);
	CHECK_EQUAL(Oh1GetBlockCount(), CONTROLLER_BLOCKS);
	Oh1Stop();
}

static void PrepareControl(Oh1Request* request, s32 handle, u8 type, u8 command, u16 value, u16 index, void* data, u16 length)
{
	static struct
	{
		u8 Type;
		u8 Request;
		u8 Endpoint;
		u16 Value;
		u16 Index;
		u16 Length;
	} parameters[4];
	static u32 next = 0;

	// the driver looks at these before the function returns, but not later
	next = (next + 1) % ARRAY_LENGTH(parameters);
	parameters[next].Type = type;
	parameters[next].Request = command;
	parameters[next].Endpoint = 0;
	parameters[next].Value = swap_u16(value);
	parameters[next].Index = swap_u16(index);
	parameters[next].Length = swap_u16(length);
	Oh1PrepareIoctlv(request, handle, USBV0_IOCTL_CTRLMSG, 6, 1);
	request->Vectors[0] = (IoctlvMessageData){ &parameters[next].Type, 1 };
	request->Vectors[1] = (IoctlvMessageData){ &parameters[next].Request, 1 };
	request->Vectors[2] = (IoctlvMessageData){ &parameters[next].Value, 2 };
	request->Vectors[3] = (IoctlvMessageData){ &parameters[next].Index, 2 };
	request->Vectors[4] = (IoctlvMessageData){ &parameters[next].Length, 2 };
	request->Vectors[5] = (IoctlvMessageData){ &parameters[next].Endpoint, 1 };
	request->Vectors[6] = (IoctlvMessageData){ data, length };
}

static s32 Control(s32 handle, u8 type, u8 command, u16 value, u16 index, void* data, u16 length)
{
	static Oh1Request request;

	PrepareControl(&request, handle, type, command, value, index, data, length);
	Oh1Send(&request);
	return Oh1Wait(&request);
}

static void PrepareTransfer(Oh1Request* request, s32 handle, u32 command, u8 endpoint, void* data, u16 length)
{
	static u8 endpoints[8];
	static u16 lengths[8];
	static u32 next = 0;

	next = (next + 1) % ARRAY_LENGTH(endpoints);
	endpoints[next] = endpoint;
	lengths[next] = length;
	Oh1PrepareIoctlv(request, handle, command, 2, 1);
	request->Vectors[0] = (IoctlvMessageData){ &endpoints[next], 1 };
	request->Vectors[1] = (IoctlvMessageData){ &lengths[next], 2 };
	request->Vectors[2] = (IoctlvMessageData){ data, length };
}

static void SendTransfer(Oh1Request* request, s32 handle, u32 command, u8 endpoint, void* data, u16 length)
{
	PrepareTransfer(request, handle, command, endpoint, data, length);
	Oh1Send(request);
}

static s32 Transfer(s32 handle, u32 command, u8 endpoint, void* data, u16 length)
{
	static Oh1Request request;

	SendTransfer(&request, handle, command, endpoint, data, length);
	return Oh1Wait(&request);
}

static s32 GetDeviceList(u8 maximum, u8 class, DeviceListEntry* list, u8* count)
{
	static Oh1Request request;

	Oh1PrepareIoctlv(&request, OH1_HUB_HANDLE, USBV0_IOCTL_GETDEVLIST, 2, 2);
	request.Vectors[0] = (IoctlvMessageData){ &maximum, 1 };
	request.Vectors[1] = (IoctlvMessageData){ &class, 1 };
	request.Vectors[2] = (IoctlvMessageData){ count, 1 };
	request.Vectors[3] = (IoctlvMessageData){ maximum == 0 ? NULL : list, maximum * sizeof(*list) };
	Oh1Send(&request);
	return Oh1Wait(&request);
}

static u8 CountDevices(void)
{
	DeviceListEntry list[4];
	u8 count = 0xFF;

	CHECK_EQUAL(GetDeviceList(ARRAY_LENGTH(list), 0, list, &count), IPC_SUCCESS);
	return count;
}

// The driver replies when the device is gone
static void SendRemovalHook(Oh1Request* request, s32 handle)
{
	request->Message.Request = (IpcRequest){ .Command = IOS_IOCTL,
		                                     .FileDescriptor = handle,
		                                     .Message.Ioctl = { USBV0_IOCTL_DEVREMOVALHOOK, NULL, 0, NULL, 0 } };
	Oh1Send(request);
}

// Sends an event and reads it, to see that the device still works
static void CheckEvent(UsbDevice* device, s32 handle, u8 endpoint)
{
	static u8 number = 0;
	u8 event[8];

	memset(event, ++number, sizeof(event));
	memset(Buffer, 0, sizeof(event));
	UsbDeviceSend(device, endpoint, event, sizeof(event) - 1);
	CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_INTRMSG, endpoint, Buffer, sizeof(event)), sizeof(event) - 1);
	CHECK_BYTES(Buffer, event, sizeof(event) - 1);
}

// ---- tests

static void TestStart(void)
{
	StartWithBluetooth();
	CHECK_EQUAL(REGISTERS->FrameInterrupt & 0x3FFF, 11999);
	CHECK_EQUAL(REGISTERS->FrameInterrupt >> 16, (11999 * 6 - 1260) / 7);
	CHECK_EQUAL(REGISTERS->PeriodicStart, 11999 * 9 / 10);
	CHECK_EQUAL((u32)REGISTERS->Hcca, EXPECTED_HCCA);
	CHECK_EQUAL(ControllerGetPortStatus(0), RH_PS_CCS | RH_PS_PES | RH_PS_PPS);
	CHECK_EQUAL(ControllerGetPortStatus(1), RH_PS_PPS);

	CHECK_EQUAL(Bluetooth.Address, 1);
	CHECK_EQUAL(Bluetooth.ConfigurationValue, 1);
	CHECK_EQUAL(Devices[1].NumberOfInterfaces, 3);
	CHECK_EQUAL(Devices[1].Endpoints[0].MaxPacketSize, 64);
	CHECK_EQUAL(Devices[1].Endpoints[1].EndpointAddress, BLUETOOTH_EVENTS);
	CHECK_EQUAL(Devices[1].Endpoints[1].MaxPacketSize, 16);
	CHECK_EQUAL(Devices[1].Endpoints[7].EndpointAddress, 0x04);
	CHECK_EQUAL(Devices[1].Endpoints[8].EndpointAddress, 0);
	StopWithoutDevices();
}

static void TestPowerOnTime(void)
{
	static const u8 times[] = { 0, 1, 50 };

	for (u32 index = 0; index < ARRAY_LENGTH(times); index++)
	{
		ControllerSetPowerOnTime(times[index]);
		StartWithBluetooth();
		Oh1RunFrames(500);
		CHECK_EQUAL(CountDevices(), 1);
		StopWithoutDevices();
	}
	ControllerSetPowerOnTime(CONTROLLER_POWER_ON_TIME);
}

static void TestBrokenController(void)
{
	ControllerStart(1);
	ControllerSetRevision(0x20);
	Oh1Start();
	CHECK(!Oh1IsRunning());
	Oh1Stop();

	// the controller belongs to something else that never gives it back
	ControllerStart(1);
	ControllerSetControl(OHCI_CTRL_IR);
	Oh1Start();
	CHECK(!Oh1IsRunning());
	Oh1Stop();

	// no memory for the driver
	for (u32 limit = 0; limit < CONTROLLER_BLOCKS; limit++)
	{
		ControllerStart(1);
		Oh1SetAllocationLimit(limit);
		Oh1Start();
		CHECK(!Oh1IsRunning());
		Oh1Stop();
	}
}

static void TestOpen(void)
{
	StartWithBluetooth();
	CHECK_EQUAL(Oh1Open(OHCI_TEST_PREFIX), OH1_HUB_HANDLE);
	CHECK_EQUAL(Oh1Close(OH1_HUB_HANDLE), IPC_SUCCESS);

	static const char* const paths[] = { OHCI_TEST_PREFIX "/57e/305", OHCI_TEST_PREFIX "/57E/305",
		                                 OHCI_TEST_PREFIX "/0x57e/0X0305", OHCI_TEST_PREFIX "/057e/305/" };
	for (u32 index = 0; index < ARRAY_LENGTH(paths); index++)
	{
		const s32 handle = Oh1Open(paths[index]);
		CHECK_EQUAL(handle, 1);
		CHECK_EQUAL(Oh1Close(handle), IPC_SUCCESS);
	}

	static const char* const wrongPaths[] = {
		OHCI_TEST_PREFIX "/57e/306",
		OHCI_TEST_PREFIX "/57e",
		OHCI_TEST_PREFIX "/57e/",
		OHCI_TEST_PREFIX "/",
		OHCI_TEST_PREFIX "x",
		// the root hub and unused places in the list are no devices
		OHCI_TEST_PREFIX "/0/0",
		// 64 characters, the longest path of IOS
		OHCI_TEST_PREFIX "/57e57e57e57e57e57e57e57e57e57e57e57e57e57e57e57e57",
		OHCI_TEST_PREFIX "/57f/305305305305305305305305305305305305305305305305",
	};
	for (u32 index = 0; index < ARRAY_LENGTH(wrongPaths); index++) CHECK(Oh1Open(wrongPaths[index]) < 0);

	// what is behind the end of the path does not count
	static const char noProduct[] = OHCI_TEST_PREFIX "/57e\0"
	                                "305";
	CHECK(Oh1Open(noProduct) < 0);

	CHECK(Oh1Close(2) < 0);
	StopWithoutDevices();
}

static void TestDeviceList(void)
{
	DeviceListEntry list[3];
	u8 count;

	ControllerStart(2);
	UsbDeviceStart(&Bluetooth, &BluetoothType);
	UsbDeviceStart(&Keyboard, &KeyboardType);
	ControllerConnect(0, &Bluetooth);
	ControllerConnect(1, &Keyboard);
	Oh1Start();
	CHECK_EQUAL(Keyboard.Address, 2);

	memset(list, 0xEE, sizeof(list));
	CHECK_EQUAL(GetDeviceList(2, 0, list, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 2);
	CHECK_EQUAL(list[0].VendorId, 0x57E);
	CHECK_EQUAL(list[0].ProductId, 0x305);
	CHECK_EQUAL(list[1].VendorId, 0x46D);
	CHECK_EQUAL(list[1].ProductId, 0xC31C);
	CHECK_EQUAL(list[2].VendorId, 0xEEEE);

	// not more than there is place for
	memset(list, 0xEE, sizeof(list));
	CHECK_EQUAL(GetDeviceList(1, 0, list, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 1);
	CHECK_EQUAL(list[1].VendorId, 0xEEEE);
	CHECK_EQUAL(GetDeviceList(0, 0, list, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 0);

	// the class of the device, and the class of one of its interfaces
	CHECK_EQUAL(GetDeviceList(3, 0xE0, list, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 1);
	CHECK_EQUAL(GetDeviceList(3, 0x03, list, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 1);
	CHECK_EQUAL(list[0].VendorId, 0x46D);
	CHECK_EQUAL(GetDeviceList(3, 0x08, list, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 0);
	StopWithoutDevices();
}

static void TestControlTransfers(void)
{
	static u8 reset[] = { 0x03, 0x0C, 0x00 };
	StartWithBluetooth();
	const s32 handle = Oh1Open(BLUETOOTH_PATH);
	const u32 blocks = Oh1GetBlockCount();

	// HCI_Reset, the first thing every game does
	CHECK_EQUAL(Control(handle, 0x20, 0, 0, 0, reset, sizeof(reset)), SETUP_SIZE + sizeof(reset));
	CHECK(Oh1WasFlushed(reset, sizeof(reset)));
	CHECK_EQUAL(Bluetooth.RequestDataLength, sizeof(reset));
	CHECK_BYTES(Bluetooth.RequestData, reset, sizeof(reset));

	// without data
	CHECK_EQUAL(Control(handle, USB_TYPE_VENDOR, 0x12, 0x3456, 0x789A, NULL, 0), SETUP_SIZE);
	static const u8 request[] = { 0x40, 0x12, 0x56, 0x34, 0x9A, 0x78, 0, 0 };
	CHECK_BYTES(Bluetooth.Request, request, sizeof(request));

	// to the console, the device can send less
	memset(Buffer, 0, sizeof(Buffer));
	CHECK_EQUAL(Control(handle, USB_DIR_IN, USB_REQ_GET_DESCRIPTOR, USB_DT_DEVICE << 8, 0, Buffer, 0x40),
	            SETUP_SIZE + sizeof(BluetoothType.Descriptor));
	CHECK_BYTES(Buffer, BluetoothType.Descriptor, sizeof(BluetoothType.Descriptor));
	CHECK_EQUAL(Buffer[sizeof(BluetoothType.Descriptor)], 0);

	// exactly the maximum packet size, and more than one page
	static const u16 lengths[] = { 64, 65, 128, PAGE_SIZE - 1, PAGE_SIZE, PAGE_SIZE + 0x20 };
	for (u32 index = 0; index < ARRAY_LENGTH(lengths); index++)
	{
		const u16 length = lengths[index];
		u8* data = &Buffer[0x80];

		CHECK_EQUAL(Control(handle, USB_TYPE_VENDOR, 1, 0, 0, &Pattern[3], length), SETUP_SIZE + length);
		CHECK_EQUAL(Bluetooth.RequestDataLength, length);
		CHECK_BYTES(Bluetooth.RequestData, &Pattern[3], length);

		memset(Buffer, 0xEE, sizeof(Buffer));
		Bluetooth.VendorData = Pattern;
		Bluetooth.VendorDataLength = length;
		CHECK_EQUAL(Control(handle, USB_DIR_IN | USB_TYPE_VENDOR, 2, 0, 0, data, length), SETUP_SIZE + length);
		CHECK_BYTES(data, Pattern, length);
		CHECK_EQUAL(data[-1], 0xEE);
		CHECK_EQUAL(data[length], 0xEE);
	}

	CHECK_EQUAL(Oh1GetBlockCount(), blocks);
	CHECK_EQUAL(Oh1Close(handle), IPC_SUCCESS);
	StopWithoutDevices();
}

static void TestWrongRequests(void)
{
	static Oh1Request request;
	StartWithBluetooth();
	const s32 handle = Oh1Open(BLUETOOTH_PATH);
	const u32 blocks = Oh1GetBlockCount();
	const u32 requestCount = Bluetooth.RequestCount;

	// every vector has to have the right size
	for (u32 vector = 0; vector < 7; vector++)
	{
		PrepareControl(&request, handle, USB_TYPE_VENDOR, 1, 0, 0, Buffer, 4);
		request.Vectors[vector].Length++;
		Oh1Send(&request);
		CHECK_EQUAL(Oh1Wait(&request), IPC_EINVAL);

		PrepareControl(&request, handle, USB_TYPE_VENDOR, 1, 0, 0, Buffer, 4);
		request.Vectors[vector].Data = NULL;
		Oh1Send(&request);
		CHECK_EQUAL(Oh1Wait(&request), IPC_EINVAL);
	}
	PrepareControl(&request, handle, USB_TYPE_VENDOR, 1, 0, 0, Buffer, 4);
	request.Message.Request.Message.Ioctlv.InputArgc = 5;
	Oh1Send(&request);
	CHECK_EQUAL(Oh1Wait(&request), IPC_EINVAL);

	// an endpoint the device does not have
	PrepareControl(&request, handle, USB_TYPE_VENDOR, 1, 0, 0, Buffer, 4);
	*(u8*)request.Vectors[5].Data = 9;
	Oh1Send(&request);
	CHECK_EQUAL(Oh1Wait(&request), IPC_EINVAL);
	CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_BLKMSG, 0x85, Buffer, 4), IPC_EINVAL);
	CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_BLKMSG, 0, Buffer, 4), IPC_EINVAL);
	CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_OUT, NULL, 0), IPC_EINVAL);
	CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_OUT, NULL, 4), IPC_EINVAL);
	PrepareTransfer(&request, handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 4);
	request.Vectors[2].Length = 5;
	Oh1Send(&request);
	CHECK_EQUAL(Oh1Wait(&request), IPC_EINVAL);

	// The controller can not reach more than 2 pages with one transfer
	CHECK_EQUAL(Control(handle, USB_TYPE_VENDOR, 1, 0, 0, &Buffer[1], PAGE_SIZE + 0x1000), IPC_EINVAL);
	CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_OUT, &Buffer[1], PAGE_SIZE + 0x1000), IPC_EINVAL);

	// commands that do not exist, and handles that are not open
	CHECK_EQUAL(Oh1Ioctl(handle, 0x33, NULL, 0), IPC_SUCCESS); // the driver ignores these
	CHECK(Oh1Ioctl(OH1_HUB_HANDLE, 0x33, NULL, 0) < 0);
	Oh1PrepareIoctlv(&request, handle, 0x33, 0, 0);
	Oh1Send(&request);
	CHECK_EQUAL(Oh1Wait(&request), IPC_EINVAL);
	CHECK(Control(2, USB_TYPE_VENDOR, 1, 0, 0, Buffer, 4) < 0);
	CHECK(Transfer(2, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 4) < 0);
	CHECK(Oh1Ioctl(2, USBV0_IOCTL_SUSPENDDEV, NULL, 0) < 0);

	CHECK_EQUAL(Bluetooth.RequestCount, requestCount);
	CHECK_EQUAL(Oh1GetBlockCount(), blocks);
	CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);
	StopWithoutDevices();
}

static void TestTransfers(void)
{
	static Oh1Request requests[3];
	StartWithBluetooth();
	const s32 handle = Oh1Open(BLUETOOTH_PATH);
	const u32 blocks = Oh1GetBlockCount();

	// the request waits until the device has something to tell
	SendTransfer(&requests[0], handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 0x10);
	Oh1RunFrames(100);
	CHECK(requests[0].IsPending);
	UsbDeviceSend(&Bluetooth, BLUETOOTH_EVENTS, Pattern, 7);
	CHECK_EQUAL(Oh1Wait(&requests[0]), 7);
	CHECK_BYTES(Buffer, Pattern, 7);
	for (u32 count = 0; count < 5; count++) CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);

	// all sizes around the packet size, at the end of a page
	for (u16 length = 1; length <= 200; length += 7)
	{
		u8* data = &Buffer[PAGE_SIZE - length / 2 - 1];

		memset(Buffer, 0xEE, sizeof(Buffer));
		UsbDeviceSend(&Bluetooth, BLUETOOTH_DATA_IN, &Pattern[length], length);
		CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_IN, data, (u16)((length + 63) / 64 * 64)), length);
		CHECK_BYTES(data, &Pattern[length], length);
		CHECK_EQUAL(data[-1], 0xEE);
		CHECK_EQUAL(data[length], 0xEE);

		const UsbEndpoint* out = &Bluetooth.Out[BLUETOOTH_DATA_OUT];
		const u32 start = out->ReceivedLength;
		CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_OUT, &Pattern[length], length), length);
		CHECK_EQUAL(out->ReceivedLength - start, length);
		CHECK_BYTES(&out->Received[start], &Pattern[length], length);
	}

	// more than one request for the same endpoint, in the right order
	for (u32 index = 0; index < ARRAY_LENGTH(requests); index++)
		SendTransfer(&requests[index], handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_IN, &Buffer[index * 0x100], 0x100);
	Oh1RunFrames(10);
	for (u32 index = 0; index < ARRAY_LENGTH(requests); index++)
	{
		CHECK(requests[index].IsPending);
		UsbDeviceSend(&Bluetooth, BLUETOOTH_DATA_IN, &Pattern[index * 0x10], 0x50);
		CHECK_EQUAL(Oh1Wait(&requests[index]), 0x50);
		CHECK_BYTES(&Buffer[index * 0x100], &Pattern[index * 0x10], 0x50);
	}

	CHECK_EQUAL(Oh1GetBlockCount(), blocks);
	StopWithoutDevices();
}

static void TestFailedTransfers(void)
{
	static const struct
	{
		UsbAnswer Answer;
		s32 Result;
	} failures[] = { { UsbStall, USBV0_ESTALL }, { UsbNoResponse, USBV0_EIO }, { UsbBrokenPacket, USBV0_EIO } };
	static Oh1Request requests[3];

	StartWithBluetooth();
	const s32 handle = Oh1Open(BLUETOOTH_PATH);
	const u32 blocks = Oh1GetBlockCount();
	UsbEndpoint* events = &Bluetooth.In[BLUETOOTH_EVENTS & 0xF];
	UsbEndpoint* data = &Bluetooth.In[BLUETOOTH_DATA_IN & 0xF];

	for (u32 index = 0; index < ARRAY_LENGTH(failures); index++)
	{
		const s32 result = failures[index].Result;

		// every stage of a control transfer
		for (UsbStage stage = UsbStageSetup; stage <= UsbStageStatus; stage++)
		{
			UsbDeviceFailRequest(&Bluetooth, USB_ANY_REQUEST, stage, failures[index].Answer, 1);
			CHECK_EQUAL(Control(handle, USB_TYPE_VENDOR, 1, 0, 0, Pattern, 0x20), result);
			CHECK_EQUAL(Control(handle, USB_TYPE_VENDOR, 1, 0, 0, Pattern, 0x20), SETUP_SIZE + 0x20);
			UsbDeviceFailRequest(&Bluetooth, USB_ANY_REQUEST, stage, failures[index].Answer, 1);
			CHECK_EQUAL(Control(handle, USB_DIR_IN, USB_REQ_GET_DESCRIPTOR, USB_DT_DEVICE << 8, 0, Buffer, 18), result);
			CHECK_EQUAL(Control(handle, USB_DIR_IN, USB_REQ_GET_DESCRIPTOR, USB_DT_DEVICE << 8, 0, Buffer, 18),
			            SETUP_SIZE + 18);
			CHECK_EQUAL(Oh1GetBlockCount(), blocks);
		}
		CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);

		// The requests that wait behind the failed one can not go on, the ones of another endpoint can. After a
		// stall the data toggle starts again, so it has to be another one before
		if (events->Toggle == 0)
			CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);
		CHECK_EQUAL(events->Toggle, 1);
		for (u32 request = 0; request < ARRAY_LENGTH(requests); request++)
		{
			const u8 endpoint = request == 2 ? BLUETOOTH_DATA_IN : BLUETOOTH_EVENTS;
			SendTransfer(&requests[request], handle, request == 2 ? USBV0_IOCTL_BLKMSG : USBV0_IOCTL_INTRMSG,
			             endpoint, &Buffer[request * 0x100], 0x40);
		}
		events->FailAnswer = failures[index].Answer;
		events->FailCount = 1;
		CHECK_EQUAL(Oh1Wait(&requests[0]), result);
		CHECK_EQUAL(Oh1Wait(&requests[1]), USBV0_EIO);
		CHECK(requests[2].IsPending);
		UsbDeviceSend(&Bluetooth, BLUETOOTH_DATA_IN, Pattern, 5);
		CHECK_EQUAL(Oh1Wait(&requests[2]), 5);
		CHECK_EQUAL(Oh1GetBlockCount(), blocks);

		// after a stall the driver of the device clears the endpoint, after another error it can just try again
		if (failures[index].Answer == UsbStall)
			CHECK_EQUAL(Control(handle, USB_RECIP_ENDPOINT, USB_REQ_CLEAR_FEATURE, 0, BLUETOOTH_EVENTS, NULL, 0), SETUP_SIZE);
		for (u32 count = 0; count < 3; count++) CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);

		// in the middle of a transfer
		UsbDeviceSend(&Bluetooth, BLUETOOTH_DATA_IN, Pattern, 0x40);
		SendTransfer(&requests[0], handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_IN, Buffer, 0x100);
		Oh1RunFrames(5);
		CHECK(requests[0].IsPending);
		data->FailAnswer = failures[index].Answer;
		data->FailCount = 1;
		CHECK_EQUAL(Oh1Wait(&requests[0]), result);
		if (failures[index].Answer == UsbStall)
			CHECK_EQUAL(Control(handle, USB_RECIP_ENDPOINT, USB_REQ_CLEAR_FEATURE, 0, BLUETOOTH_DATA_IN, NULL, 0), SETUP_SIZE);
		UsbDeviceSend(&Bluetooth, BLUETOOTH_DATA_IN, &Pattern[index], 0x90);
		CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_IN, Buffer, 0x100), 0x90);
		CHECK_BYTES(Buffer, &Pattern[index], 0x90);
		CHECK_EQUAL(Oh1GetBlockCount(), blocks);
	}

	// a device that sends more than there is place for
	UsbDeviceSend(&Bluetooth, BLUETOOTH_EVENTS, Pattern, 0x10);
	memset(Buffer, 0xEE, sizeof(Buffer));
	CHECK_EQUAL(Transfer(handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 8), USBV0_EIO);
	CHECK_EQUAL(Buffer[8], 0xEE);
	StopWithoutDevices();
}

static void TestClose(void)
{
	static Oh1Request requests[4], hook;
	StartWithBluetooth();
	const u32 blocks = Oh1GetBlockCount();

	for (u32 round = 0; round < 3; round++)
	{
		const s32 handle = Oh1Open(BLUETOOTH_PATH);
		CHECK_EQUAL(handle, 1);
		CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);

		// only one request can wait for the removal of a device
		SendRemovalHook(&hook, handle);
		CHECK_EQUAL(Oh1Ioctl(handle, USBV0_IOCTL_DEVREMOVALHOOK, NULL, 0), IPC_EEXIST);

		SendTransfer(&requests[0], handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 0x40);
		SendTransfer(&requests[1], handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, &Buffer[0x40], 0x40);
		SendTransfer(&requests[2], handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_IN, &Buffer[0x80], 0x40);
		Oh1RunFrames(round * 2);
		for (u32 index = 0; index < 3; index++) CHECK(requests[index].IsPending);
		CHECK(hook.IsPending);

		// closing the device ends all of its requests
		CHECK_EQUAL(Oh1Close(handle), IPC_SUCCESS);
		for (u32 index = 0; index < 3; index++)
		{
			CHECK(!requests[index].IsPending);
			CHECK_EQUAL(requests[index].Result, 0);
		}
		CHECK(!hook.IsPending);
		CHECK_EQUAL(hook.Result, IPC_ENOENT);
		CHECK_EQUAL(Oh1GetBlockCount(), blocks);
	}
	StopWithoutDevices();
}

static void TestPorts(void)
{
	static Oh1Request request;
	static u8 port;
	static u32 value;

	StartWithBluetooth();
	CHECK_EQUAL(Oh1Ioctl(OH1_HUB_HANDLE, USBV0_IOCTL_GETHUBSTATUS, &value, 4), IPC_SUCCESS);
	CHECK_EQUAL(value & 0xFF, 2);
	CHECK_EQUAL(Oh1Ioctl(OH1_HUB_HANDLE, USBV0_IOCTL_GETHUBSTATUS, &value, 3), IPC_EINVAL);

	for (port = 0; port < 3; port++)
	{
		Oh1PrepareIoctlv(&request, OH1_HUB_HANDLE, USBV0_IOCTL_GETPORTSTATUS, 1, 1);
		request.Vectors[0] = (IoctlvMessageData){ &port, 1 };
		request.Vectors[1] = (IoctlvMessageData){ &value, 4 };
		Oh1Send(&request);
		CHECK_EQUAL(Oh1Wait(&request), port < 2 ? IPC_SUCCESS : IPC_EINVAL);
		if (port < 2)
			CHECK_EQUAL(value, ControllerGetPortStatus(port));

		value = RH_PS_PPS;
		Oh1PrepareIoctlv(&request, OH1_HUB_HANDLE, USBV0_IOCTL_SETPORTSTATUS, 2, 0);
		request.Vectors[0] = (IoctlvMessageData){ &port, 1 };
		request.Vectors[1] = (IoctlvMessageData){ &value, 4 };
		Oh1Send(&request);
		CHECK_EQUAL(Oh1Wait(&request), port < 2 ? IPC_SUCCESS : IPC_EINVAL);
	}

	const s32 handle = Oh1Open(BLUETOOTH_PATH);
	for (u32 count = 0; count < 2; count++)
	{
		CHECK_EQUAL(Oh1Ioctl(handle, USBV0_IOCTL_SUSPENDDEV, NULL, 0), IPC_SUCCESS);
		CHECK(ControllerGetPortStatus(0) & RH_PS_PSS);
		CHECK_EQUAL(Oh1Ioctl(handle, USBV0_IOCTL_RESUMEDEV, NULL, 0), IPC_SUCCESS);
		CHECK(!(ControllerGetPortStatus(0) & RH_PS_PSS));
		// resuming a device that is not suspended is no error
		CHECK_EQUAL(Oh1Ioctl(handle, USBV0_IOCTL_RESUMEDEV, NULL, 0), IPC_SUCCESS);
		CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);
	}
	CHECK_EQUAL(Oh1Ioctl(handle, USBV0_IOCTL_SUSPENDDEV, &value, 4), IPC_EINVAL);
	StopWithoutDevices();
}

static void TestHotplug(void)
{
	static Oh1Request event, data, hook;

	StartWithBluetooth();
	const u32 blocks = Oh1GetBlockCount();
	for (u32 round = 0; round < 6; round++)
	{
		const s32 handle = Oh1Open(BLUETOOTH_PATH);
		CHECK_EQUAL(handle, 1);
		CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);
		SendRemovalHook(&hook, handle);
		SendTransfer(&event, handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 0x40);
		SendTransfer(&data, handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_IN, &Buffer[0x40], 0x40);

		// everything that waits for a device that is gone gets an answer
		ControllerDisconnect(0);
		Oh1RunFrames(100);
		CHECK(!event.IsPending && event.Result < 0);
		CHECK(!data.IsPending && data.Result < 0);
		CHECK(!hook.IsPending);
		CHECK_EQUAL(hook.Result, IPC_SUCCESS);
		CHECK_EQUAL(CountDevices(), 0);
		CHECK_EQUAL(Oh1GetBlockCount(), CONTROLLER_BLOCKS);

		// the old handle does not work anymore
		CHECK(Transfer(handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 0x40) < 0);
		CHECK(Control(handle, USB_TYPE_VENDOR, 1, 0, 0, Buffer, 4) < 0);
		CHECK(Oh1Ioctl(handle, USBV0_IOCTL_DEVREMOVALHOOK, NULL, 0) < 0);
		CHECK(Oh1Open(BLUETOOTH_PATH) < 0);
		Oh1Close(handle);

		// another port, with another device
		UsbDeviceStart(&Keyboard, &KeyboardType);
		ControllerConnect(1, &Keyboard);
		Oh1RunFrames(500);
		const s32 keyboard = Oh1Open(KEYBOARD_PATH);
		CHECK(keyboard > 0);
		CHECK_EQUAL(CountDevices(), 1);
		CheckEvent(&Keyboard, keyboard, KEYBOARD_KEYS);

		// The controller asks a keyboard for its keys only every 8 frames, so here the driver notices first that
		// it is gone
		SendTransfer(&event, keyboard, USBV0_IOCTL_INTRMSG, KEYBOARD_KEYS, Buffer, 8);
		const u32 frame = Keyboard.In[KEYBOARD_KEYS & 0xF].LastFrame;
		for (u32 count = 0; count < 8 && Keyboard.In[KEYBOARD_KEYS & 0xF].LastFrame == frame; count++)
			Oh1RunFrames(1);
		ControllerDisconnect(1);
		Oh1RunFrames(100);
		CHECK(!event.IsPending);
		CHECK_EQUAL(event.Result, IPC_ENOENT);
		CHECK_EQUAL(CountDevices(), 0);
		CHECK_EQUAL(Oh1GetBlockCount(), CONTROLLER_BLOCKS);

		UsbDeviceStart(&Bluetooth, &BluetoothType);
		ControllerConnect(0, &Bluetooth);
		Oh1RunFrames(500);
		CHECK_EQUAL(CountDevices(), 1);
		CHECK_EQUAL(Oh1GetBlockCount(), blocks);
	}

	// so fast that the driver only sees the new device
	ControllerDisconnect(0);
	UsbDeviceStart(&Bluetooth, &BluetoothType);
	ControllerConnect(0, &Bluetooth);
	Oh1RunFrames(500);
	CHECK_EQUAL(CountDevices(), 1);
	CHECK_EQUAL(Bluetooth.ConfigurationValue, 1);
	CHECK_EQUAL(Oh1GetBlockCount(), blocks);
	const s32 handle = Oh1Open(BLUETOOTH_PATH);
	CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);

	// the connection has to be stable for 100 ms, before that the driver does not use the device
	UsbDeviceStart(&Keyboard, &KeyboardType);
	ControllerConnect(1, &Keyboard);
	Oh1RunFrames(95);
	CHECK_EQUAL(ControllerGetPortStatus(1) & (RH_PS_PRS | RH_PS_PES), 0);

	// many changes while the driver is busy with the device
	for (u32 count = 0; count < 100; count++)
	{
		ControllerSetPortChange(0, RH_PS_OCIC);
		Oh1RunFrames(1);
	}
	Oh1RunFrames(100);
	CHECK_EQUAL(CountDevices(), 2);
	ControllerDisconnect(1);
	Oh1RunFrames(100);
	CHECK_EQUAL(CountDevices(), 1);

	// the other changes of a port do not matter
	ControllerSetPortChange(0, RH_PS_PESC | RH_PS_OCIC);
	Oh1RunFrames(100);
	CHECK_EQUAL(ControllerGetPortStatus(0) & 0xFFFF0000, 0);
	CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);
	StopWithoutDevices();
}

// A device that is removed while the controller is in the middle of the list with the control endpoints
static void TestRemovalDuringRequest(void)
{
	static Oh1Request request;

	StartWithBluetooth();
	const s32 handle = Oh1Open(BLUETOOTH_PATH);
	for (u32 round = 0; round < 12; round++)
	{
		UsbDeviceStart(&Keyboard, &KeyboardType);
		ControllerConnect(1, &Keyboard);
		Oh1RunFrames(500);
		CHECK_EQUAL(CountDevices(), 2);

		UsbDeviceFailRequest(&Bluetooth, USB_ANY_REQUEST, UsbStageData, UsbNak, 40 + round);
		PrepareControl(&request, handle, USB_TYPE_VENDOR, 1, 0, 0, Pattern, 0x20);
		Oh1Send(&request);
		Oh1RunFrames(10 + round);
		ControllerDisconnect(1);
		Oh1RunFrames(10);
		CHECK_EQUAL(CountDevices(), 1);
		CHECK_EQUAL(Oh1Wait(&request), SETUP_SIZE + 0x20);
	}
	StopWithoutDevices();
}

static void TestTooManyDevices(void)
{
	static UsbDevice devices[CONTROLLER_MAX_PORTS];

	// there is only place for 3 devices
	ControllerStart(CONTROLLER_MAX_PORTS);
	for (u8 port = 0; port < CONTROLLER_MAX_PORTS; port++)
	{
		UsbDeviceStart(&devices[port], &KeyboardType);
		ControllerConnect(port, &devices[port]);
	}
	Oh1Start();
	CHECK_EQUAL(CountDevices(), 3);

	// a free place can be used again
	ControllerDisconnect(1);
	Oh1RunFrames(100);
	ControllerDisconnect(3);
	Oh1RunFrames(100);
	CHECK_EQUAL(CountDevices(), 2);
	UsbDeviceStart(&devices[3], &KeyboardType);
	ControllerConnect(3, &devices[3]);
	Oh1RunFrames(500);
	CHECK_EQUAL(CountDevices(), 3);
	CHECK_EQUAL(devices[3].Address, 2);
	StopWithoutDevices();
}

static void TestBrokenDevices(void)
{
	static const u8 requests[] = { USB_REQ_SET_ADDRESS, USB_REQ_GET_DESCRIPTOR, USB_REQ_SET_CONFIGURATION };

	for (u32 index = 0; index < ARRAY_LENGTH(requests); index++)
	{
		for (UsbAnswer answer = UsbStall; answer <= UsbBrokenPacket; answer++)
		{
			ControllerStart(2);
			UsbDeviceStart(&OtherDevice, &KeyboardType);
			UsbDeviceStart(&Bluetooth, &BluetoothType);
			ControllerConnect(0, &OtherDevice);
			ControllerConnect(1, &Bluetooth);

			// one mistake is not a problem
			UsbDeviceFailRequest(&OtherDevice, requests[index], UsbStageStatus, answer, 1);
			Oh1Start();
			CHECK(Oh1IsRunning());
			CHECK_EQUAL(CountDevices(), 2);
			CHECK_EQUAL(OtherDevice.ConfigurationValue, 1);

			// a device that never works does not stop the others
			ControllerDisconnect(0);
			Oh1RunFrames(100);
			UsbDeviceStart(&OtherDevice, &KeyboardType);
			UsbDeviceFailRequest(&OtherDevice, requests[index], UsbStageStatus, answer, USB_ALWAYS);
			ControllerConnect(0, &OtherDevice);
			Oh1RunFrames(1000);
			CHECK_EQUAL(CountDevices(), 1);
			const s32 handle = Oh1Open(BLUETOOTH_PATH);
			CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);

			// it does not answer when the next one has no address yet
			ControllerDisconnect(1);
			Oh1RunFrames(100);
			UsbDeviceStart(&Keyboard, &KeyboardType);
			ControllerConnect(1, &Keyboard);
			Oh1RunFrames(1000);
			CHECK_EQUAL(CountDevices(), 1);
			CheckEvent(&Keyboard, Oh1Open(KEYBOARD_PATH), KEYBOARD_KEYS);
			StopWithoutDevices();
		}
	}

	// packets without a size
	static UsbDeviceType type;
	type = KeyboardType;
	type.Descriptor[7] = 0;
	ControllerStart(1);
	UsbDeviceStart(&OtherDevice, &type);
	ControllerConnect(0, &OtherDevice);
	Oh1Start();
	CHECK_EQUAL(CountDevices(), 0);
	StopWithoutDevices();
}

static u8 FoundInterfaces;

// Starts with a device that has this configuration, and gives back the number of endpoints the driver found. The result
// is -1 when the driver does not use the device
static s32 StartWithConfiguration(const u8* configuration, u16 size)
{
	static UsbDeviceType type;
	s32 endpoints = 0;

	type = KeyboardType;
	type.Configuration = configuration;
	type.ConfigurationSize = size;
	ControllerStart(1);
	UsbDeviceStart(&OtherDevice, &type);
	ControllerConnect(0, &OtherDevice);
	Oh1Start();
	CHECK(Oh1IsRunning());
	const u8 count = CountDevices();
	CHECK(count <= 1);
	FoundInterfaces = Devices[1].NumberOfInterfaces;
	for (u32 index = 1; index < MAX_USB_ENDPOINTS; index++)
		endpoints += Devices[1].Endpoints[index].EndpointAddress != 0;

	StopWithoutDevices();
	return count == 0 ? -1 : endpoints;
}

static void TestStrangeDescriptors(void)
{
	static u8 configuration[0x200];
	const u16 size = KeyboardType.ConfigurationSize;

	CHECK_EQUAL(StartWithConfiguration(KeyboardType.Configuration, size), 1);

	// every byte with some other values, the device does not have to work but the driver does
	static const u8 values[] = { 0, 1, 8, 0x80, 0xFF };
	for (u32 position = 9; position < size; position++)
	{
		for (u32 value = 0; value < ARRAY_LENGTH(values); value++)
		{
			memcpy(configuration, KeyboardType.Configuration, size);
			configuration[position] = values[value];
			CHECK(StartWithConfiguration(configuration, size) <= 1);
		}
	}

	// the changes that make a descriptor useless
	static const struct
	{
		u8 Position;
		u8 Value;
		u8 Interfaces;
		s8 Endpoints;
	} changes[] = {
		{ 9, 8, 0, 0 },     // an interface that is too short
		{ 11, 0x40, 0, 0 }, // the number of the interface is too big
		{ 13, 0, 0, 0 },    // it has no endpoints
		{ 27, 6, 1, 0 },    // an endpoint that is too short
		{ 29, 0x80, 1, 0 }, // this is the control endpoint, that is always there
	};
	for (u32 index = 0; index < ARRAY_LENGTH(changes); index++)
	{
		memcpy(configuration, KeyboardType.Configuration, size);
		configuration[changes[index].Position] = changes[index].Value;
		CHECK_EQUAL(StartWithConfiguration(configuration, size), changes[index].Endpoints);
		CHECK_EQUAL(FoundInterfaces, changes[index].Interfaces);
	}

	// a total length that is not true
	static const struct
	{
		u16 Length;
		s32 Endpoints;
	} lengths[] = { { 0, -1 }, { 8, -1 }, { 9, 0 }, { 0x20, 0 }, { 0x80, 1 }, { 0x1000, 1 }, { 0xFFFF, -1 } };
	for (u32 index = 0; index < ARRAY_LENGTH(lengths); index++)
	{
		memcpy(configuration, KeyboardType.Configuration, size);
		configuration[2] = (u8)lengths[index].Length;
		configuration[3] = (u8)(lengths[index].Length >> 8);
		CHECK_EQUAL(StartWithConfiguration(configuration, size), lengths[index].Endpoints);
	}

	// Interfaces with the numbers 0, 5, 10... only the first two are used, also when there are more than there is
	// place for
	u16 total = 9;
	memcpy(configuration, KeyboardType.Configuration, total);
	for (u8 interface = 0; interface < 14; interface++)
	{
		memcpy(&configuration[total], &KeyboardType.Configuration[9], 9);
		configuration[total + 2] = (u8)(interface * 5);
		memcpy(&configuration[total + 9], &KeyboardType.Configuration[27], 7);
		configuration[total + 9 + 2] = (u8)(USB_DIR_IN | (interface + 1));
		total = (u16)(total + 9 + 7);
	}
	configuration[2] = (u8)total;
	configuration[3] = (u8)(total >> 8);
	CHECK_EQUAL(StartWithConfiguration(configuration, total), 2);
	CHECK_EQUAL(FoundInterfaces, 2);

	// 8 interfaces with 4 endpoints each, there is only place for 15 endpoints
	static const u8 types[] = { USB_ENDPOINT_XFER_INT, USB_ENDPOINT_XFER_BULK, USB_ENDPOINT_XFER_ISOC,
		                        USB_ENDPOINT_XFER_CONTROL };
	u16 length = 9;
	memcpy(configuration, KeyboardType.Configuration, length);
	for (u8 interface = 0; interface < 9; interface++)
	{
		const u8 descriptor[] = { 9, USB_DT_INTERFACE, interface, 0, 4, 0xFF, 0, 0, 0 };
		memcpy(&configuration[length], descriptor, sizeof(descriptor));
		length = (u16)(length + sizeof(descriptor));
		for (u8 index = 0; index < 4; index++)
		{
			const u8 number = (u8)(interface * 2 + index / 2 + 1);
			const u8 endpoint[] = {
				7, USB_DT_ENDPOINT, (u8)((index & 1 ? USB_DIR_IN : 0) | (number & 0xF)), types[index], 8, 0,
				32
			};
			memcpy(&configuration[length], endpoint, sizeof(endpoint));
			length = (u16)(length + sizeof(endpoint));
		}
	}
	configuration[2] = (u8)length;
	configuration[3] = (u8)(length >> 8);
	CHECK_EQUAL(StartWithConfiguration(configuration, length), MAX_USB_ENDPOINTS - 1);
}

static void TestAlternateSetting(void)
{
	static u8 configuration[0x40];

	// the driver chooses the first setting of an interface, also when that is not 0
	memcpy(configuration, KeyboardType.Configuration, KeyboardType.ConfigurationSize);
	configuration[9 + 3] = 2;
	CHECK_EQUAL(StartWithConfiguration(configuration, KeyboardType.ConfigurationSize), 1);
	CHECK_EQUAL(OtherDevice.AlternateSettings[0], 2);
}

static void TestMemory(void)
{
	// every allocation can fail. The driver replies and nothing gets lost
	StartWithBluetooth();
	const s32 handle = Oh1Open(BLUETOOTH_PATH);
	const u32 blocks = Oh1GetBlockCount();
	for (u32 limit = 0; limit < 8; limit++)
	{
		Oh1SetAllocationLimit(limit);
		const s32 result = Control(handle, USB_TYPE_VENDOR, 1, 0, 0, Pattern, 0x20);
		CHECK_EQUAL(result, limit < 5 ? IPC_EMAX : SETUP_SIZE + 0x20);
		CHECK_EQUAL(Oh1GetBlockCount(), blocks);

		Oh1SetAllocationLimit(limit);
		UsbDeviceSend(&Bluetooth, BLUETOOTH_EVENTS, Pattern, 4);
		const s32 length = Transfer(handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 0x10);
		CHECK_EQUAL(length, limit < 2 ? IPC_EMAX : 4);
		if (length < 0)
			Bluetooth.In[BLUETOOTH_EVENTS & 0xF].MessageCount = 0;
		CHECK_EQUAL(Oh1GetBlockCount(), blocks);
	}
	Oh1SetAllocationLimit(OH1_NO_LIMIT);
	CheckEvent(&Bluetooth, handle, BLUETOOTH_EVENTS);
	StopWithoutDevices();

	// also when it looks for devices
	bool isFound = false;
	for (u32 limit = CONTROLLER_BLOCKS; !isFound; limit++)
	{
		ControllerStart(1);
		UsbDeviceStart(&Bluetooth, &BluetoothType);
		ControllerConnect(0, &Bluetooth);
		Oh1SetAllocationLimit(limit);
		Oh1Start();
		CHECK(Oh1IsRunning());
		Oh1SetAllocationLimit(OH1_NO_LIMIT);
		CHECK(CountDevices() <= 1);
		isFound = Devices[1].NumberOfInterfaces == 3 && Devices[1].Endpoints[7].EndpointAddress == 0x04 &&
		          Bluetooth.ConfigurationValue == 1;
		CHECK(limit < 200);
		StopWithoutDevices();
	}
}

// Requests for all endpoints at the same time, while the controller interrupts the driver at any moment
static void TestInterruptions(void)
{
	static Oh1Request event, input, output, control, hook, queued[3];
	UsbEndpoint* data = &Bluetooth.In[BLUETOOTH_DATA_IN & 0xF];

	for (u32 seed = 1; seed <= 40; seed++)
	{
		Oh1SetInterruptions(seed * 0x9E3779B1);
		StartWithBluetooth();
		const s32 handle = Oh1Open(BLUETOOTH_PATH);
		CHECK_EQUAL(handle, 1);
		const u32 blocks = Oh1GetBlockCount();

		for (u32 round = 0; round < 20; round++)
		{
			// a transfer only ends early when the last packet is not full
			const u16 length = (u16)(1 + (seed * 37 + round * 101) % 500 / 64 * 64 + (seed + round * 5) % 63);
			const u8* source = &Pattern[round * 16];
			UsbEndpoint* out = &Bluetooth.Out[BLUETOOTH_DATA_OUT];
			out->ReceivedLength = 0;

			memset(Buffer, 0xEE, sizeof(Buffer));
			SendTransfer(&event, handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 0x40);
			SendTransfer(&input, handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_IN, &Buffer[0x100], 0x200);
			UsbDeviceSend(&Bluetooth, BLUETOOTH_EVENTS, source, 13);
			SendTransfer(&output, handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_OUT, (void*)source, length);
			UsbDeviceSend(&Bluetooth, BLUETOOTH_DATA_IN, source, length);
			PrepareControl(&control, handle, USB_TYPE_VENDOR, 1, 0, 0, (void*)source, length);
			const bool isFailing = round % 4 == 3;
			if (isFailing)
				UsbDeviceFailRequest(&Bluetooth, USB_ANY_REQUEST, (UsbStage)(seed % 3), UsbStall, 1);
			Oh1Send(&control);

			CHECK_EQUAL(Oh1Wait(&event), 13);
			CHECK_BYTES(Buffer, source, 13);
			CHECK_EQUAL(Oh1Wait(&input), length);
			CHECK_BYTES(&Buffer[0x100], source, length);
			CHECK_EQUAL(Buffer[0x100 + length], 0xEE);
			CHECK_EQUAL(Oh1Wait(&output), length);
			CHECK_BYTES(out->Received, source, length);
			CHECK_EQUAL(Oh1Wait(&control), isFailing ? USBV0_ESTALL : SETUP_SIZE + length);
			CHECK_EQUAL(Oh1GetBlockCount(), blocks);
		}

		// close it or pull it out while there are requests, just when some of them are finished or fail
		for (u32 round = 0; round < 10; round++)
		{
			const bool isRemoved = round == 9 && (seed & 1);

			CHECK_EQUAL(Oh1Open(BLUETOOTH_PATH), handle);
			SendRemovalHook(&hook, handle);
			UsbDeviceSend(&Bluetooth, BLUETOOTH_EVENTS, Pattern, 5);
			SendTransfer(&event, handle, USBV0_IOCTL_INTRMSG, BLUETOOTH_EVENTS, Buffer, 0x40);
			SendTransfer(&input, handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_IN, &Buffer[0x100], 0x200);
			for (u32 index = 0; index < ARRAY_LENGTH(queued); index++)
				SendTransfer(&queued[index], handle, USBV0_IOCTL_BLKMSG, BLUETOOTH_DATA_IN, &Buffer[0x400], 0x200);
			PrepareControl(&control, handle, USB_TYPE_VENDOR, 1, 0, 0, Pattern, 0x100);
			Oh1Send(&control);
			Oh1RunFrames((seed + round) % 4);
			data->FailAnswer = UsbNoResponse;
			data->FailCount = 1;

			if (isRemoved)
				ControllerDisconnect(0);
			else
				CHECK_EQUAL(Oh1Close(handle), IPC_SUCCESS);
			Oh1RunFrames(isRemoved ? 200 : 10);
			CHECK(!event.IsPending && !input.IsPending && !control.IsPending && !hook.IsPending);
			for (u32 index = 0; index < ARRAY_LENGTH(queued); index++) CHECK(!queued[index].IsPending);
			CHECK_EQUAL(Oh1GetBlockCount(), isRemoved ? CONTROLLER_BLOCKS : blocks);
			data->FailCount = 0;
			Bluetooth.In[BLUETOOTH_EVENTS & 0xF].MessageCount = 0;
		}

		CHECK_EQUAL(CountDevices(), seed & 1 ? 0 : 1);
		StopWithoutDevices();
	}
}

int main(void)
{
	for (u32 index = 0; index < sizeof(Pattern); index++) Pattern[index] = (u8)(index * 7 + index / 251);

	Oh1SetAllocationLimit(OH1_NO_LIMIT);
	if (TestIsPart("start"))
	{
		TestStart();
		TestPowerOnTime();
		TestBrokenController();
		TestOpen();
		TestDeviceList();
	}
	if (TestIsPart("transfers"))
	{
		TestControlTransfers();
		TestWrongRequests();
		TestTransfers();
		TestFailedTransfers();
		TestClose();
	}
	if (TestIsPart("ports"))
		TestPorts();
	if (TestIsPart("hotplug"))
	{
		TestHotplug();
		TestRemovalDuringRequest();
		TestTooManyDevices();
	}
	if (TestIsPart("devices"))
		TestBrokenDevices();
	if (TestIsPart("descriptors"))
	{
		TestStrangeDescriptors();
		TestAlternateSetting();
	}
	if (TestIsPart("memory"))
		TestMemory();
	if (TestIsPart("interruptions"))
		TestInterruptions();
	TestPrint("%s: %u bytes of the stack and %u of the stack for interrupts\n", OHCI_TEST_NAME, Oh1GetStackUse(false),
	          Oh1GetStackUse(true));
	return TestFinish(OHCI_TEST_NAME);
}
