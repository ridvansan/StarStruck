/*
        StarStruck - a Free Software reimplementation for the Nintendo/BroadOn
IOS. oh1 - usb ohci implementation in ios

        Copyright (C) 2025	Alberto Mardegan <mardy@users.sourceforge.net>

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/syscalls.h>
#include <ios/printk.h>
#include <ios/errno.h>
#include <ios/irq.h>
#include <string.h>

#include "module.h"
#include "memory.h"
#include "communications.h"
#include "deviceManagement.h"

#ifndef OHCI_TRANSFER_BASE
#define OHCI_TRANSFER_BASE  ((void*)0x13880400)
#endif
#define OH1_TRANSFER_BASE   OHCI_TRANSFER_BASE
#define OH1_TRANSFER_SIZE   (0x1000)
/* 63 = 32 + 16 + 8 + 4 + 2 + 1, that is the number of interrupt endpoint
 * descriptors. */
#define INTERRUPT_ENDPOINTS 63
#define RH_PS_CHANGES       (RH_PS_CSC | RH_PS_PESC | RH_PS_PSSC | RH_PS_OCIC | RH_PS_PRSC)
#define ATTACH_ATTEMPTS     3
static OhciEndpointDescriptor* _ohciInterruptEndpoints = OH1_TRANSFER_BASE;
static USBControlMessage* _controlRequest = NULL;
static u8 _endpointIndexes[] = { 62, 60, 56, 48, 32, 0 };

static void EnableModuleInterrupts(OH1ModuleControl* module)
{
	module->HardwareRegisters->EnableInterrupts = OHCI_INTR_MIE;
}

static void DisableModuleInterrupts(OH1ModuleControl* module)
{
	module->HardwareRegisters->DisableInterrupts = OHCI_INTR_MIE;
}

static void AppendControlEndpoint(OH1ModuleControl* module, OhciEndpointDescriptor* endpoint)
{
	OhciEndpointDescriptor* controlHead;
	OhciEndpointDescriptor* next;

	controlHead = module->HardwareRegisters->ControlHeadEndpoint;
	if (controlHead == NULL)
	{
		module->HardwareRegisters->ControlHeadEndpoint = endpoint;
	}
	else
	{
		for (next = controlHead->Next; next != NULL && endpoint != controlHead; next = controlHead->Next)
		{
			controlHead = swap_ptr(next);
		}

		if (controlHead != endpoint)
		{
			controlHead->Next = swap_ptr(endpoint);
		}
	}
}

static void AppendBulkEndpoint(OH1ModuleControl* module, OhciEndpointDescriptor* endpoint)
{
	OhciEndpointDescriptor* last;
	OhciEndpointDescriptor* lastSwapped;

	last = module->HardwareRegisters->BulkHeadEndpoint;
	if (!last)
	{
		module->HardwareRegisters->BulkHeadEndpoint = endpoint;
	}
	else
	{
		if (endpoint != last)
		{
			lastSwapped = last->Next;
			while ((lastSwapped != NULL && (last = swap_ptr(lastSwapped), endpoint != last)))
			{
				lastSwapped = last->Next;
			}
		}
		if (last != endpoint)
		{
			last->Next = swap_ptr(endpoint);
		}
	}
}

static void AppendEndpoint(OH1ModuleControl* module, OhciEndpointDescriptor* endpoint)
{
	OhciEndpointDescriptor* head;
	OhciEndpointDescriptor* nextEndpoint;

	head = module->EndpointDescriptors + _endpointIndexes[0];
	nextEndpoint = head->Next;
	while (nextEndpoint != NULL)
	{
		head = swap_ptr(nextEndpoint);
		nextEndpoint = head->Next;
	}
	head->Next = swap_ptr(endpoint);
}

static void FlushEndpoint(OH1ModuleControl* module, OhciEndpointDescriptor* endpoint)
{
	u32 dw0 = swap_u32(endpoint->dw0);
	endpoint->dw0 = swap_u32(dw0 & ~ED_SKIP);
	OSDCFlushRange(endpoint, sizeof(*endpoint));
	OSAhbFlushTo(module->AHBDevice);
}

static int ResetDevice(OH1ModuleControl* module, u8 port)
{
	int attempts = 4;

	if (module->HardwareRegisters->RootHubPortStatus[port] & RH_PS_CCS)
	{
		module->HardwareRegisters->RootHubPortStatus[port] = RH_PS_PRS;
		SleepModule(module, 20000);
		do
		{
			if (module->HardwareRegisters->RootHubPortStatus[port] & RH_PS_PRSC)
			{
				module->HardwareRegisters->RootHubPortStatus[port] = RH_PS_PRSC;
				/* The device has 10 ms before it has to answer */
				SleepModule(module, 10000);
				return IPC_SUCCESS;
			}
			attempts--;
			SleepModule(module, 10);
		}
		while (attempts != 0);
	}
	return IPC_NOTREADY;
}

static void SetControlStatusRegister(OH1ModuleControl* module, u32 controlFlag, u32 commandStatus)
{
	volatile OhciRegs* moduleRegisters = module->HardwareRegisters;

	if ((moduleRegisters->Control & controlFlag) == 0)
		moduleRegisters->Control |= controlFlag;

	moduleRegisters->CommandStatus = commandStatus;
}

static OhciEndpointDescriptor* GetInterruptEndpointDescriptor(OH1ModuleControl* module, u8 interval)
{
	int level = 0;

	for (u32 halved = interval / 2; halved != 0; halved /= 2) level++;

	if (level > 5)
		level = 5;

	for (int index = _endpointIndexes[level]; index < INTERRUPT_ENDPOINTS; index++)
	{
		OhciEndpointDescriptor* endpointDescriptor = &module->EndpointDescriptors[index];
		u32 dw0 = swap_u32(endpointDescriptor->dw0);
		if (!(dw0 & ED_WII31))
		{
			endpointDescriptor->dw0 = swap_u32(dw0 | ED_WII31);
			return endpointDescriptor;
		}
	}
	return NULL;
}

static s8 GetAvailableDeviceIndex(OH1ModuleControl* module, u8 port, u8 zero, bool isLowSpeedDevice)
{
	s8 deviceIndex = 1;
	while (deviceIndex < MAX_USB_DEVICES && Devices[deviceIndex].DeviceType != DEV_TYPE_NONE) deviceIndex++;

	if (deviceIndex == MAX_USB_DEVICES)
	{
		printk("No device slots available!\n");
		return 0;
	}

	OhciEndpointDescriptor* endpoint = AllocateEndpointDescriptor();
	if (endpoint == NULL)
		return 0;

	WiiTransferDescriptor* transfer = AllocateTransferDescriptor();
	if (transfer == NULL)
	{
		FreeMemory(endpoint);
		return 0;
	}

	OH1Device* device = &Devices[deviceIndex];
	u16 size = isLowSpeedDevice ? 8 : 32;
	memset(device, 0, sizeof(*device));
	device->PortIndex = port;
	device->DeviceType = DEV_TYPE_DEVICE;
	device->Zero = zero;
	device->IsLowSpeed = isLowSpeedDevice;
	device->Endpoints[0].Descriptor = endpoint;
	device->Endpoints[0].TransferDescriptor = transfer;
	device->Endpoints[0].MaxPacketSize = size;

	endpoint->Tail = swap_ptr(transfer);
	endpoint->Head = swap_ptr(transfer);
	endpoint->Next = NULL;
	u32 dw0 = ED_SET(MPS, size);
	if (isLowSpeedDevice)
		dw0 |= ED_LOWSPEED;
	endpoint->dw0 = swap_u32(dw0);
	AppendControlEndpoint(module, endpoint);
	return deviceIndex;
}

static void PopulateTransfer(WiiTransferDescriptor* transfer, IORequestPacket* ioRequest, char* data,
                             u16 length, u32 dw0, u32 interruptDelay)
{
	char* ptr;

	ptr = ValidateMemoryAddress(data);
	transfer->std.CurrentBuffer = swap_ptr(ptr);
	transfer->std.LastBuffer = swap_ptr(ptr + (length - 1));
	transfer->std.dw0 = swap_u32(dw0 | TD_SET(DI, interruptDelay));
	transfer->IORequestPacket = ioRequest;
	transfer->Length = length;
	ioRequest->Counter++;
}

static int SetupEndpoint(OH1ModuleControl* module, DeviceEndpoint* deviceEndpoint, s8 deviceIndex)
{
	OhciTransferDescriptor* transfer;
	OhciEndpointDescriptor* endpoint;
	u32 dw0;
	u8 transferType = deviceEndpoint->Attributes & USB_ENDPOINT_XFERTYPE_MASK;
	if (transferType == USB_ENDPOINT_XFER_ISOC)
	{
		deviceEndpoint->IsocTransferDescriptor = AllocateIsocTransferDescriptor();
		transfer = &deviceEndpoint->IsocTransferDescriptor->Header;
	}
	else
	{
		deviceEndpoint->TransferDescriptor = AllocateTransferDescriptor();
		transfer = &deviceEndpoint->TransferDescriptor->std;
	}

	if (!transfer)
		return IPC_ENOMEM;

	if (transferType == USB_ENDPOINT_XFER_INT)
	{
		endpoint = GetInterruptEndpointDescriptor(module, deviceEndpoint->Interval);
	}
	else
	{
		endpoint = AllocateEndpointDescriptor();
	}

	if (!endpoint)
	{
		FreeMemory(transfer);
		return IPC_ENOMEM;
	}

	deviceEndpoint->Descriptor = endpoint;
	void* td_swapped = swap_ptr(transfer);
	endpoint->Head = td_swapped;
	endpoint->Tail = td_swapped;
	if (deviceEndpoint->EndpointAddress & USB_DIR_IN)
	{
		dw0 = ED_IN;
	}
	else
	{
		dw0 = ED_OUT;
	}
	dw0 |= ED_SET(EN, deviceEndpoint->EndpointAddress) | ED_SET(FA, deviceIndex) |
	       ED_SET(MPS, deviceEndpoint->MaxPacketSize) | ED_SKIP | ED_WII31;
	if (Devices[deviceIndex].IsLowSpeed)
		dw0 |= ED_LOWSPEED;
	if (transferType == USB_ENDPOINT_XFER_ISOC)
		dw0 |= ED_ISO;
	endpoint->dw0 = swap_u32(dw0);
	return IPC_SUCCESS;
}

static int SendControlMessageAsync(OH1ModuleControl* module, USBControlMessage* controlMessage,
                                   IpcMessage* ipcMessage, s32 queueId, s8 deviceIndex)
{
	WiiTransferDescriptor* nextTransfer;
	WiiTransferDescriptor* transferDescriptor;
	s8 endpointIndex;
	WiiTransferDescriptor* dataTransferDescriptor;
	OhciEndpointDescriptor* endpoint;
	u32 dw0;
	OhciTransferDescriptor* tail;
	WiiTransferDescriptor* transferTail;
	int rc = IPC_SUCCESS;

	if (!IsTransferPossible(controlMessage->Oh1.Data, swap_u16(controlMessage->Length)))
		return IPC_EINVAL;

	DisableModuleInterrupts(module);
	OSAhbFlushFrom(module->AHBDeviceToFlush);
	OSAhbFlushTo(AHB_STARLET);
	OSDCFlushRange(controlMessage, sizeof(*controlMessage));
	IORequestPacket* ioRequest = OSAllocateMemory(_moduleHeap, sizeof(IORequestPacket));
	nextTransfer = AllocateTransferDescriptor();

	u16 length = swap_u16(controlMessage->Length);
	if (length == 0)
	{
		dataTransferDescriptor = NULL;
	}
	else
	{
		dataTransferDescriptor = AllocateTransferDescriptor();
		OSDCFlushRange(controlMessage->Oh1.Data, length);
	}
	transferDescriptor = AllocateTransferDescriptor();
	if (!ioRequest || !nextTransfer || (!dataTransferDescriptor && length != 0) || !transferDescriptor)
	{
		rc = IPC_EMAX; /* TODO: why this error code? */
		goto error;
	}

	if (controlMessage->Oh1.Endpoint == 0)
	{
		endpointIndex = 0;
	}
	else
	{
		endpointIndex = FindEndpointIndex(deviceIndex, controlMessage->Oh1.Endpoint);
		if (endpointIndex < 1)
		{
			rc = IPC_EINVAL;
			/* The original code was not freeing the memory here! */
			goto error;
		}
	}
	endpoint = Devices[deviceIndex].Endpoints[endpointIndex].Descriptor;
	ioRequest->RequestMessage = ipcMessage;
	ioRequest->Queue = queueId;
	ioRequest->Counter = 0;
	ioRequest->Transferred = 0;
	ioRequest->Error = 0;
	ioRequest->EndpointDescriptor = endpoint;
	ioRequest->MessageData = controlMessage->Oh1.Data;
	ioRequest->Size = length;
	ioRequest->ControlMessage = (queueId == -1) ? controlMessage : NULL;
	if (length != 0)
	{
		u32 dw0 = TD_SET(CC, TD_NOTACCESSED) | TD_SET(DT, 0x3) | /* DataToggle is set to 1 for control transfers */
		          TD_R;
		dw0 |= (controlMessage->RequestType & USB_ENDPOINT_DIR_MASK) == USB_DIR_IN ? TD_DP_IN : TD_DP_OUT;
		PopulateTransfer(dataTransferDescriptor, ioRequest, controlMessage->Oh1.Data, length, dw0, 1);
	}
	/* TODO: check this condition: maybe it should be USB_DIR_IN? */
	if (length == 0 || (controlMessage->RequestType & USB_ENDPOINT_DIR_MASK) == USB_DIR_OUT)
	{
		dw0 = TD_DP_IN;
	}
	else
	{
		dw0 = TD_DP_OUT;
	}
	PopulateTransfer(transferDescriptor, ioRequest, NULL, 0, dw0 | TD_SET(CC, 0xf) | TD_SET(DT, 0x3), 0);
	void* td_swapped = endpoint->Tail;
	ioRequest->TransferDescriptor = nextTransfer;
	transferTail = swap_ptr(td_swapped);
	nextTransfer = ioRequest->TransferDescriptor;
	PopulateTransfer(transferTail, ioRequest, (char*)controlMessage, 8, TD_SET(CC, 0xf) | TD_SET(DT, 0x2), 2);
	ioRequest->TransferDescriptor = transferTail;
	if (dataTransferDescriptor)
	{
		transferTail->std.Next = swap_ptr(dataTransferDescriptor);
		dataTransferDescriptor->std.Next = swap_ptr(transferDescriptor);
	}
	else
	{
		transferTail->std.Next = swap_ptr(transferDescriptor);
	}
	tail = swap_ptr(nextTransfer);
	transferDescriptor->std.Next = tail;
	OSAhbFlushFrom(AHB_1);
	endpoint->Tail = tail;
	FlushEndpoint(module, endpoint);
	SetControlStatusRegister(module, OHCI_CTRL_CLE, OHCI_CS_CLF);

	EnableModuleInterrupts(module);
	return rc;

error:
	if (ioRequest != NULL)
		OSFreeMemory(_moduleHeap, ioRequest);
	if (nextTransfer != NULL)
		FreeMemory(nextTransfer);
	if (dataTransferDescriptor != NULL)
		FreeMemory(dataTransferDescriptor);
	if (transferDescriptor != NULL)
		FreeMemory(transferDescriptor);

	EnableModuleInterrupts(module);
	return rc;
}

/* Waits for the end of the transfer. The result is 0, or the error */
static int SendControlMessage(OH1ModuleControl* module, s8 deviceIndex, USBControlMessage* message)
{
	int rc;
	s32 result;

	rc = SendControlMessageAsync(module, message, NULL, module->TimerQueue, deviceIndex);
	if (rc >= 0)
		rc = OSReceiveMessage(module->TimerQueue, &result, 0);
	if (rc >= 0 && result < 0)
		rc = result;

	return rc;
}

static int AddEndpoint(OH1ModuleControl* module, s8 deviceIndex, u8 endpointIndex, const u8* descriptor)
{
	DeviceEndpoint* deviceEndpoint = &Devices[deviceIndex].Endpoints[endpointIndex];

	/* The descriptor doesn't have to be aligned */
	deviceEndpoint->Attributes = descriptor[3];
	deviceEndpoint->MaxPacketSize = (u16)(descriptor[4] | ((u16)descriptor[5] << 8));
	deviceEndpoint->Interval = descriptor[6];
	deviceEndpoint->EndpointAddress = descriptor[2];
	int rc = SetupEndpoint(module, deviceEndpoint, deviceIndex);
	if (rc < 0)
		return rc;

	u8 xfer_type = deviceEndpoint->Attributes & USB_ENDPOINT_XFERTYPE_MASK;
	if (xfer_type == USB_ENDPOINT_XFER_ISOC)
	{
		AppendEndpoint(module, deviceEndpoint->Descriptor);
	}
	else if (xfer_type == USB_ENDPOINT_XFER_CONTROL)
	{
		AppendControlEndpoint(module, deviceEndpoint->Descriptor);
	}
	else if (xfer_type == USB_ENDPOINT_XFER_BULK)
	{
		AppendBulkEndpoint(module, deviceEndpoint->Descriptor);
	}
	return IPC_SUCCESS;
}

/* Adds the interfaces and their endpoints. What the device says about the sizes
 * and numbers doesn't have to be true */
static int ParseDescriptors(OH1ModuleControl* module, s8 deviceIndex,
                            const UsbConfigurationDescriptor* configuration, size_t totalLength)
{
	const u8* position = (const u8*)configuration;
	const u8* end = position + totalLength;
	u8 endpointIndex = 1;
	u32 usedSlotsMask = 0;
	/* Only the first setting of an interface is used */
	bool isInterfaceUsed = false;

	while (position + sizeof(UsbDescriptorHeader) <= end)
	{
		const UsbDescriptor* descriptor = (const UsbDescriptor*)position;
		u8 length = descriptor->Header.Length;
		if (length < sizeof(UsbDescriptorHeader) || position + length > end)
			break;

		if (descriptor->Header.DescriptorType == USB_DT_INTERFACE && length >= USB_DT_INTERFACE_SIZE)
		{
			const UsbInterfaceDescriptor* interface = &descriptor->Interface;
			u8 number = interface->InterfaceNumber;

			isInterfaceUsed = number < MAX_USB_INTERFACES && interface->NumberOfEndpoints != 0 &&
			                  (usedSlotsMask & 1u << number) == 0;
			if (isInterfaceUsed)
			{
				usedSlotsMask |= 1u << number;
				AddInterface(deviceIndex, number, interface->AlternateSetting, interface->InterfaceClass,
				             interface->InterfaceSubClass, interface->InterfaceProtocol);
			}
		}
		else if (descriptor->Header.DescriptorType == USB_DT_ENDPOINT && length >= USB_DT_ENDPOINT_SIZE &&
		         isInterfaceUsed && (position[2] & USB_ENDPOINT_NUMBER_MASK) != 0)
		{
			if (endpointIndex >= MAX_USB_ENDPOINTS)
				break;

			int rc = AddEndpoint(module, deviceIndex, endpointIndex++, position);
			if (rc < 0)
				return rc;
		}
		position += length;
	}
	return IPC_SUCCESS;
}

static int GetDeviceDescriptor(OH1ModuleControl* module, s8 deviceIndex, s8 outputDeviceIndex, UsbDeviceDescriptor* output)
{
	USBControlMessage* msg = _controlRequest;

	memset(msg, 0, sizeof(*msg));
	msg->RequestType = USB_DIR_IN;
	msg->Request = USB_REQ_GET_DESCRIPTOR;
	msg->Value = USB_DT_DEVICE;
	msg->Index = 0;
	msg->Length = swap_u16(PADDED4_SIZEOF(*output));
	msg->Oh1.Data = output;
	msg->Oh1.Endpoint = 0;
	msg->Oh1.DeviceIndex = outputDeviceIndex;
	return SendControlMessage(module, deviceIndex, msg);
}

static int GetConfiguration(OH1ModuleControl* module, s8 deviceIndex, UsbConfigurationDescriptor* output, u16 length)
{
	USBControlMessage* msg = _controlRequest;

	memset(msg, 0, sizeof(*msg));
	msg->RequestType = USB_DIR_IN;
	msg->Request = USB_REQ_GET_DESCRIPTOR;
	msg->Value = USB_DT_CONFIG;
	msg->Length = swap_u16(length);
	msg->Oh1.Data = output;
	msg->Oh1.DeviceIndex = deviceIndex;
	return SendControlMessage(module, deviceIndex, msg);
}

/* Sends a standard request without data */
static int SetDeviceValue(OH1ModuleControl* module, s8 deviceIndex, u8 requestType, u8 request, u16 value, u16 index)
{
	USBControlMessage* msg = _controlRequest;

	memset(msg, 0, sizeof(*msg));
	msg->RequestType = requestType;
	msg->Request = request;
	msg->Value = swap_u16(value);
	msg->Index = swap_u16(index);
	return SendControlMessage(module, deviceIndex, msg);
}

static int ConfigureDevice(OH1ModuleControl* module, s8 deviceIndex, UsbDeviceDescriptor* device,
                           UsbConfigurationDescriptor* configuration)
{
	UsbConfigurationDescriptor* configurationReply;
	int rc;

	rc = SetDeviceValue(module, deviceIndex, USB_DIR_OUT | USB_TYPE_STANDARD, USB_REQ_SET_ADDRESS, (u16)deviceIndex, 0);
	if (rc != 0)
		return rc;

	/* A device has 2 ms to start using its new address */
	SleepModule(module, 2000);
	SetDeviceFunctionAddress(deviceIndex);
	rc = GetDeviceDescriptor(module, deviceIndex, deviceIndex, device);
	if (rc != 0)
		return rc;

	if (device->MaxPacketSize0 == 0)
		return USBV0_EIO;

	SetMaxPacketSize(deviceIndex, device->MaxPacketSize0);
	//some devices' descriptors are too big for the standard packet size
	//this is why we do a fetch, set max packet size, then fetch again
	rc = GetDeviceDescriptor(module, deviceIndex, deviceIndex, device);
	if (rc != 0)
		return rc;

	SetDeviceVendor(deviceIndex, swap_u16(device->VendorId));
	SetDeviceProductId(deviceIndex, swap_u16(device->ProductId));
	u8 device_class = device->DeviceClass;
	if ((device_class != USB_DEVICE_CLASS_DEVICE) && (device_class != USB_DEVICE_CLASS_HUB))
	{
		SetDeviceClass(deviceIndex, device_class, device->DeviceSubClass, device->DeviceProtocol);
	}

	rc = GetConfiguration(module, deviceIndex, configuration, PADDED4_SIZEOF(*configuration));
	if (rc != 0)
		return rc;

	SetMaxPower(deviceIndex, configuration->MaxPower);
	u16 total_length = swap_u16(configuration->TotalLength);
	if (total_length < USB_DT_CONFIG_SIZE)
		return USBV0_EIO;

	configurationReply = OSAlignedAllocateMemory(_moduleHeap, total_length, 32);
	if (!configurationReply)
		return IPC_ENOMEM;

	memset(configurationReply, 0, total_length);
	rc = GetConfiguration(module, deviceIndex, configurationReply, total_length);
	if (rc == 0)
		rc = ParseDescriptors(module, deviceIndex, configurationReply, total_length);

	OSFreeMemory(_moduleHeap, configurationReply);
	if (rc != 0)
		return rc;

	rc = SetDeviceValue(module, deviceIndex, USB_DIR_OUT, USB_REQ_SET_CONFIGURATION, configuration->ConfigurationValue, 0);
	if (rc != 0)
		return rc;

	u8 num_interfaces = Devices[deviceIndex].NumberOfInterfaces;
	for (int i_interface = 0; i_interface < num_interfaces; i_interface++)
	{
		DeviceInterface* iface = &Devices[deviceIndex].Interfaces[i_interface];
		if (iface->AlternateSetting == 0)
			continue;

		rc = SetDeviceValue(module, deviceIndex, USB_RECIP_INTERFACE, USB_REQ_SET_INTERFACE,
		                    iface->AlternateSetting, iface->InterfaceNumber);
		if (rc != 0)
			return rc;
	}
	return 0;
}

static void DisableEndpoint(OH1ModuleControl* module, OhciEndpointDescriptor* endpoint)
{
	u32 dw0 = swap_u32(endpoint->dw0);
	endpoint->dw0 = swap_u32(dw0 | ED_SKIP);
	OSDCFlushRange(endpoint, sizeof(*endpoint));
	OSAhbFlushTo(module->AHBDevice);
}

/* Ends all requests of a device with the error, or with the number of bytes that
 * were transferred when it is 0 */
static void CancelRequests(OH1ModuleControl* module, s8 deviceIndex, s32 error)
{
	DeviceEndpoint* endpoints = Devices[deviceIndex].Endpoints;

	for (int index = 0; index < MAX_USB_ENDPOINTS; index++)
	{
		if (endpoints[index].Descriptor != NULL)
			DisableEndpoint(module, endpoints[index].Descriptor);
	}

	/* The controller can be busy with an endpoint until the end of the frame, that
	 * is 1 ms */
	SleepModule(module, 2000);

	DisableModuleInterrupts(module);
	OSAhbFlushFrom(module->AHBDeviceToFlush);
	OSAhbFlushTo(AHB_STARLET);
	for (int index = 0; index < MAX_USB_ENDPOINTS; index++)
	{
		if (endpoints[index].Descriptor != NULL)
			CloseEndpoint(module, endpoints[index].Descriptor, error);
	}
	EnableModuleInterrupts(module);
}

/* Takes the endpoint out of the list, the result is the new start of the list */
static OhciEndpointDescriptor* RemoveFromList(OhciEndpointDescriptor* first, const OhciEndpointDescriptor* endpoint)
{
	if (first == endpoint)
		return first != NULL ? swap_ptr(first->Next) : NULL;

	for (OhciEndpointDescriptor* current = first; current != NULL; current = swap_ptr(current->Next))
	{
		if (current->Next == swap_ptr(endpoint))
			current->Next = endpoint->Next;
	}
	return first;
}

static void ReleaseEndpoint(OH1ModuleControl* module, OhciEndpointDescriptor* endpoint)
{
	volatile OhciRegs* registers = module->HardwareRegisters;

	/* The empty transfer at the end is the only one that is left */
	FreeMemory(swap_ptr(endpoint->Tail));
	if (endpoint >= module->EndpointDescriptors && endpoint < module->EndpointDescriptors + INTERRUPT_ENDPOINTS)
	{
		/* These always stay in the list, see GetInterruptEndpointDescriptor */
		endpoint->dw0 = swap_u32(ED_SKIP);
		endpoint->Head = NULL;
		endpoint->Tail = NULL;
		return;
	}

	registers->ControlHeadEndpoint = RemoveFromList(registers->ControlHeadEndpoint, endpoint);
	registers->BulkHeadEndpoint = RemoveFromList(registers->BulkHeadEndpoint, endpoint);
	RemoveFromList(module->EndpointDescriptors + _endpointIndexes[0], endpoint);
	FreeMemory(endpoint);
}

static void ReleaseDevice(OH1ModuleControl* module, s8 deviceIndex)
{
	volatile OhciRegs* registers = module->HardwareRegisters;
	OH1Device* device = &Devices[deviceIndex];

	CancelRequests(module, deviceIndex, IPC_ENOENT);

	/* The controller remembers where it is in the lists, so it has to stop using
	 * them. It also keeps finished transfers for up to 2 frames */
	u32 control = registers->Control;
	registers->Control = control & ~(OHCI_CTRL_PLE | OHCI_CTRL_CLE | OHCI_CTRL_BLE);
	SleepModule(module, 4000);

	for (int index = 0; index < MAX_USB_ENDPOINTS; index++)
	{
		if (device->Endpoints[index].Descriptor != NULL)
			ReleaseEndpoint(module, device->Endpoints[index].Descriptor);
	}
	memset(device, 0, sizeof(*device));

	registers->ControlCurrentEndpoint = 0;
	registers->BulkCurrentEndpoint = 0;
	registers->Control = control;
	registers->CommandStatus = OHCI_CS_CLF | OHCI_CS_BLF;
}

static int EnumerateDevice(OH1ModuleControl* module, u8 port)
{
	size_t descriptorSize = PADDED4_SIZEOF(UsbDeviceDescriptor);
	size_t configurationSize = PADDED4_SIZEOF(UsbConfigurationDescriptor);

	int rc = ResetDevice(module, port);
	if (rc != 0)
		return rc;

	bool isLowSpeed = (module->HardwareRegisters->RootHubPortStatus[port] & RH_PS_LSDA) != 0;
	s8 deviceIndex = GetAvailableDeviceIndex(module, port, 0, isLowSpeed);
	if (deviceIndex == 0)
		return IPC_EMAX;

	rc = IPC_ENOMEM;
	UsbDeviceDescriptor* device = OSAlignedAllocateMemory(_moduleHeap, descriptorSize, 32);
	UsbConfigurationDescriptor* configuration = OSAlignedAllocateMemory(_moduleHeap, configurationSize, 32);
	if (device && configuration)
	{
		memset(device, 0, descriptorSize);
		memset(configuration, 0, configurationSize);
		rc = ConfigureDevice(module, deviceIndex, device, configuration);
	}

	// 5 is OH0/OHCI0, 6 is OH1
	const char* deviceName = (module->DeviceEvent == IRQ_OHCI0) ? "OH0:" : "OH1:";
	if (rc == 0)
	{
		printk("%s configured USB device at port %u, vid: 0x%04x "
		       "pid: 0x%04x\n",
		       deviceName, port, swap_u16(device->VendorId), swap_u16(device->ProductId));
	}
	else
	{
		printk("%s unable to configure the USB device at port %u: %d\n", deviceName, port, rc);
		ReleaseDevice(module, deviceIndex);
	}

	if (device)
		OSFreeMemory(_moduleHeap, device);
	if (configuration)
		OSFreeMemory(_moduleHeap, configuration);
	return rc;
}

static void AttachDevice(OH1ModuleControl* module, u8 port)
{
	volatile u32* portStatus = &module->HardwareRegisters->RootHubPortStatus[port];

	for (int attempt = 0; attempt < ATTACH_ATTEMPTS && (*portStatus & RH_PS_CCS); attempt++)
	{
		if (EnumerateDevice(module, port) == 0)
			return;
	}

	/* This disables the port. Otherwise the device could answer to the address of
	 * the next device that is attached */
	*portStatus = RH_PS_CCS;
}

static void DetachDevice(OH1ModuleControl* module, u8 port)
{
	for (s8 deviceIndex = 1; deviceIndex < MAX_USB_DEVICES; deviceIndex++)
	{
		if (Devices[deviceIndex].DeviceType != DEV_TYPE_DEVICE || Devices[deviceIndex].PortIndex != port)
			continue;

		IpcMessage* removalMessage = Devices[deviceIndex].IpcMessage;
		ReleaseDevice(module, deviceIndex);
		if (removalMessage != NULL)
			OSResourceReply(removalMessage, IPC_SUCCESS);
	}
}

int InitialiseModule(OH1ModuleControl* module)
{
	int relIndexOfNext;
	int indexOfNext;
	OhciEndpointDescriptor* endpoint;
	int index;
	int numberOfEntriesInLevel;
	int baseIndex;
	int baseIndexOfNext;

	/* This function fills the "next" pointers in all the interrupt endpoint
     * descriptors. The OHCI specs defines this table in figure 3-4 at page 10:
     * there are 32 entries in the interrupt table at the first level (which is
     * used for endpoints having poll interval of 32 ms), and their "next"
     * pointers converge into 16 entries (interval: 16 ms), which in turn
     * converge into 8 entries (interval: 8 ms), then 4, then 2, up to the final
     * entry, which is triggered at every millisecond. */
	memset(_ohciInterruptEndpoints, 0, OH1_TRANSFER_SIZE);
	baseIndexOfNext = 32;
	baseIndex = 0;
	numberOfEntriesInLevel = 32;
	do
	{
		if (numberOfEntriesInLevel != 0)
		{
			for (int index_in_level = 0; index_in_level < numberOfEntriesInLevel; index_in_level++)
			{
				index = baseIndex + index_in_level;
				_ohciInterruptEndpoints[index].dw0 = swap_u32(ED_SKIP);

				relIndexOfNext = index_in_level % (numberOfEntriesInLevel / 2);
				indexOfNext = relIndexOfNext + baseIndexOfNext;
				endpoint = _ohciInterruptEndpoints + indexOfNext;
				_ohciInterruptEndpoints[index].Next = swap_ptr(endpoint);
			}
		}
		baseIndex += numberOfEntriesInLevel;
		numberOfEntriesInLevel /= 2;
		baseIndexOfNext += numberOfEntriesInLevel;
	}
	while (numberOfEntriesInLevel > 1);
	_ohciInterruptEndpoints[62].dw0 = swap_u32(ED_SKIP);
	_ohciInterruptEndpoints[62].Next = NULL;

	module->EndpointDescriptors = _ohciInterruptEndpoints;
	return 0;
}

int QueryModuleDevices(OH1ModuleControl* module)
{
	u32 rootHubDescriptionB;
	u32 numberOfPorts;
	volatile OhciRegs* registers;
	u8 portIndex;
	u8* downstream_ports_ptr;
	u32 rootHubDescription;
	u32 oldRootHubDescription;

	oldRootHubDescription = module->HardwareRegisters->RootHubDiscriptorA;
	rootHubDescription = oldRootHubDescription & ~RH_A_RESERVED;
	_controlRequest = OSAlignedAllocateMemory(_moduleHeap, sizeof(USBControlMessage), 32);
	if (_controlRequest == NULL)
	{
		DisableModuleInterrupts(module);
		return IPC_EMAX;
	}

	numberOfPorts = module->NumberOfDownstreamPorts = rootHubDescription & RH_A_NDP;
	downstream_ports_ptr = &module->NumberOfDownstreamPorts;
	Devices[0].DeviceType = DEV_TYPE_HUB;
	Devices[0].Interfaces[0].InterfaceNumber = *downstream_ports_ptr;
	registers = module->HardwareRegisters;
	if (!(rootHubDescription & RH_A_NPS))
	{
		/* Ports are power switched */
		rootHubDescriptionB = registers->RootHubDiscriptorB & RH_B_DR;
		/* Mark all our ports as removable */
		for (u8 i = 1; i < numberOfPorts; i++)
		{
			rootHubDescriptionB |= 1 << (i + 16);
		}

		rootHubDescription |= RH_A_PSM;
		if (!(rootHubDescription & RH_A_NOCP))
		{
			/* No current protection */
			rootHubDescription |= (RH_A_OCPM | RH_A_PSM);
		}
		registers->RootHubDiscriptorA = rootHubDescription;
		registers->RootHubDiscriptorB = rootHubDescriptionB;
	}
	registers->RootHubDiscriptorA = (oldRootHubDescription & ~(RH_A_RESERVED | RH_A_NOCP | RH_A_OCPM)) | RH_A_NPS;
	registers->RootHubStatus = (registers->RootHubStatus & ~RH_HS_RESERVED) | RH_HS_OCIC | RH_HS_LPSC;
	for (u8 index = 0; index < numberOfPorts; index++)
	{
		/* Power up all ports */
		registers->RootHubPortStatus[index] = RH_PS_PPS;
	}
	/* power on to power good time */
	u32 potpgt = (registers->RootHubDiscriptorA >> RH_A_POTPGT_SHIFT) & RH_A_POTPGT_MASK;
	SleepModule(module, potpgt * 2000);
	numberOfPorts = module->NumberOfDownstreamPorts;
	for (portIndex = 0; portIndex < numberOfPorts; portIndex++)
	{
		/* If there is another change after this HandleStatusChange will see it */
		registers->RootHubPortStatus[portIndex] = RH_PS_CHANGES;
		AttachDevice(module, portIndex);
	}
	return IPC_SUCCESS;
}

int ProcessControlMessage(OH1ModuleControl* module, IpcMessage* ipcMessage)
{
	const IpcRequest* request = &ipcMessage->Request;
	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	u32 inputCount = ioctlv->InputArgc;
	u32 ioCount = ioctlv->IoArgc;
	if (inputCount != 6 || ioCount != 1)
	{
		printk("readcount[%u], writecount[%u] bad\n", inputCount, ioCount);
		return IPC_EINVAL;
	}

	const IoctlvMessageData* vector = ioctlv->MessageData;
	if (vector[0].Length != 1 || !vector[0].Data || vector[1].Length != 1 || !vector[1].Data ||
	    vector[2].Length != 2 || !vector[2].Data || vector[3].Length != 2 || !vector[3].Data ||
	    vector[4].Length != 2 || !vector[4].Data || vector[5].Length != 1 || !vector[5].Data ||
	    vector[6].Length != swap_u16(*(u16*)vector[4].Data) || (vector[6].Length != 0 && !vector[6].Data))
	{
		printk("parameter validity check failed\n");
		return IPC_EINVAL;
	}

	USBControlMessage* controlMessage = OSAlignedAllocateMemory(_moduleHeap, sizeof(*controlMessage), 32);
	if (!controlMessage)
	{
		printk("failed to allocate ohcctrlreq\n");
		return IPC_EMAX;
	}

	controlMessage->RequestType = *(u8*)vector[0].Data;
	controlMessage->Request = *(u8*)vector[1].Data;
	controlMessage->Value = *(u16*)vector[2].Data;
	controlMessage->Index = *(u16*)vector[3].Data;
	controlMessage->Length = *(u16*)vector[4].Data;
	controlMessage->Oh1.Data = vector[6].Data;
	controlMessage->Oh1.Endpoint = *(u8*)vector[5].Data;
	controlMessage->Oh1.DeviceIndex = (s8)request->FileDescriptor;
	int rc = SendControlMessageAsync(module, controlMessage, ipcMessage, -1, *(s8*)((int)&request->FileDescriptor + 3));
	if (rc < 0)
		OSFreeMemory(_moduleHeap, controlMessage);

	return rc;
}

int ProcessInterruptBlockMessage(OH1ModuleControl* module, IpcMessage* ipcMessage)
{
	s8 deviceIndex;
	const IoctlvMessageData* vector;
	char* data;
	s8 endpointIndex;
	u32 num_in;
	u32 num_io;
	u32 command;
	OhciEndpointDescriptor* endpoint;
	OhciTransferDescriptor* new_tail_swapped;
	WiiTransferDescriptor* xfer_desc;
	int ret = 0;
	u8 bEndpoint;

	const IpcRequest* request = &ipcMessage->Request;
	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	num_in = ioctlv->InputArgc;
	num_io = ioctlv->IoArgc;
	if (num_in != 2 || num_io != 1)
	{
		printk("readcount[%u], writecount[%u] bad\n", num_in, num_io);
		return IPC_EINVAL;
	}

	vector = ioctlv->MessageData;
	if (vector[0].Length != 1 || !vector[0].Data || vector[1].Length != 2 || !vector[1].Data)
	{
		return IPC_EINVAL;
	}

	u16 length = *(u16*)vector[1].Data;
	if (length != vector[2].Length || (length != 0 && !vector[2].Data) || !IsTransferPossible(vector[2].Data, length))
	{
		return IPC_EINVAL;
	}
	bEndpoint = *(u8*)vector[0].Data;
	data = (void*)vector[2].Data;
	deviceIndex = *(s8*)((int)&request->FileDescriptor + 3);
	DisableModuleInterrupts(module);
	OSAhbFlushFrom(module->AHBDeviceToFlush);
	OSAhbFlushTo(AHB_STARLET);
	command = ioctlv->Ioctl;
	IORequestPacket* irp = OSAllocateMemory(_moduleHeap, sizeof(*irp));
	if (!irp)
	{
		ret = IPC_EMAX;
		goto error_reenable_interrupts;
	}

	if (length == 0 || bEndpoint == 0)
	{
		ret = IPC_EINVAL;
		goto error_free_irp;
	}

	OSDCFlushRange(data, length);
	endpointIndex = FindEndpointIndex(deviceIndex, bEndpoint);
	if (endpointIndex < 1)
	{
		ret = IPC_EINVAL;
		goto error_free_irp;
	}

	endpoint = Devices[deviceIndex].Endpoints[endpointIndex].Descriptor;
	irp->Transferred = 0;
	irp->Counter = 0;
	irp->Error = 0;
	irp->Queue = -1;
	irp->EndpointDescriptor = endpoint;
	irp->RequestMessage = ipcMessage;
	irp->MessageData = data;
	irp->Size = length;
	irp->ControlMessage = NULL;
	WiiTransferDescriptor* new_tail = AllocateTransferDescriptor();
	if (!new_tail)
	{
		ret = IPC_EMAX;
		goto error_free_irp;
	}

	xfer_desc = swap_ptr(endpoint->Tail);
	if (xfer_desc == NULL)
	{
		printk("td dummy == NULL\n");
	}
	else if (xfer_desc->std.CurrentBuffer != NULL)
	{
		printk("warning: dummy TD is not an empty TD: td = %p cbp = %p "
		       "typ = %u\n",
		       xfer_desc, xfer_desc->std.CurrentBuffer, command);
	}

	u32 direction = (bEndpoint & USB_DIR_IN) ? TD_DP_IN : TD_DP_OUT;
	PopulateTransfer(xfer_desc, irp, data, length, direction | TD_SET(CC, 0xf) | TD_R, 0);
	irp->TransferDescriptor = xfer_desc;
	new_tail_swapped = swap_ptr(new_tail);
	xfer_desc->std.Next = new_tail_swapped;
	endpoint->Tail = new_tail_swapped;
	OSAhbFlushFrom(AHB_1);
	FlushEndpoint(module, endpoint);
	if (command == USBV0_IOCTL_INTRMSG)
	{
		u32 ctrl_reg = module->HardwareRegisters->Control;
		if (!(ctrl_reg & OHCI_CTRL_PLE))
		{
			module->HardwareRegisters->Control = ctrl_reg | OHCI_CTRL_PLE;
		}
	}
	else if (command == USBV0_IOCTL_BLKMSG)
	{
		SetControlStatusRegister(module, OHCI_CTRL_BLE, OHCI_CS_BLF);
	}
	irp = NULL; /* We don't want to free it */

error_free_irp:
	if (irp != NULL)
	{
		OSFreeMemory(_moduleHeap, irp);
	}

error_reenable_interrupts:
	EnableModuleInterrupts(module);
	return ret;
}

int SleepModule(OH1ModuleControl* module, u32 timeout)
{
	int rc;
	void* message;

	/* A timer without a timeout never sends its message */
	if (timeout == 0)
		return IPC_SUCCESS;

	rc = OSRestartTimer(module->Timer, timeout, 0);
	if (rc < 0)
	{
		printk("usleept: RestartTimer (tmr = %d usec = %u) failed: %d\n", module->Timer, timeout, rc);
	}
	else
	{
		rc = OSReceiveMessage(module->TimerQueue, &message, 0);
		OSStopTimer(module->Timer);
	}
	return rc;
}

void HandleStatusChange(OH1ModuleControl* module, int /*unused*/)
{
	volatile OhciRegs* regs = module->HardwareRegisters;

	for (u8 portIndex = 0; portIndex < module->NumberOfDownstreamPorts; portIndex++)
	{
		/* Clear the changes before looking at the port, a change after this gives
		 * a new interrupt */
		u32 changes = regs->RootHubPortStatus[portIndex] & RH_PS_CHANGES;
		regs->RootHubPortStatus[portIndex] = changes;
		if (!(changes & RH_PS_CSC))
			continue;

		/* There can be another device now, even when the port is connected */
		DetachDevice(module, portIndex);
		if (regs->RootHubPortStatus[portIndex] & RH_PS_CCS)
		{
			/* The connection has to be stable for 100 ms */
			SleepModule(module, 100000);
			AttachDevice(module, portIndex);
		}
	}
	regs->EnableInterrupts = OHCI_INTR_RHSC;
}

int SuspendDevice(OH1ModuleControl* module, u8 port)
{
	volatile OhciRegs* regs;

	if (port >= module->NumberOfDownstreamPorts)
		return IPC_EINVAL;

	regs = module->HardwareRegisters;
	if (!(regs->RootHubPortStatus[port] & RH_PS_CCS))
		return IPC_NOTREADY;

	// PortSuspendStatus
	regs->RootHubPortStatus[port] = RH_PS_PSS;
	if (!(regs->RootHubPortStatus[port] & RH_PS_PSS))
		return IPC_UNKNOWN;

	return IPC_SUCCESS;
}

int ResumeDevice(OH1ModuleControl* module, u8 port)
{
	volatile OhciRegs* regs;

	if (port >= module->NumberOfDownstreamPorts)
		return IPC_EINVAL;

	regs = module->HardwareRegisters;
	if (!(regs->RootHubPortStatus[port] & RH_PS_PSS))
		return IPC_SUCCESS;

	// ClearSuspendStatus, the controller needs 20 ms to wake the device up
	regs->RootHubPortStatus[port] = RH_PS_POCI;
	for (int attempts = 10; attempts > 0; attempts--)
	{
		SleepModule(module, 10000);
		if (!(regs->RootHubPortStatus[port] & RH_PS_PSS))
		{
			/* And the device has 10 ms before it has to answer */
			SleepModule(module, 10000);
			return IPC_SUCCESS;
		}
	}
	return IPC_UNKNOWN;
}

/* Ends the requests that wait for this endpoint, see CancelRequests. The controller
 * may not use the endpoint now */
void CloseEndpoint(OH1ModuleControl* module, OhciEndpointDescriptor* endpoint, s32 error)
{
	WiiTransferDescriptor* head;
	WiiTransferDescriptor* tail;

	OSAhbFlushFrom(module->AHBDeviceToFlush);
	OSAhbFlushTo(module->AHBDevice);
	u32 headField = (u32)swap_ptr(endpoint->Head);
	head = (void*)(headField & 0xfffffff0);
	u32 headFlags = headField & (ED_C | ED_H);
	tail = swap_ptr(endpoint->Tail);
	if (head != tail)
	{
		while (IsTransferDescriptorOnHead(head) && (head != tail))
		{
			IORequestPacket* ioRequest = head->IORequestPacket;
			ioRequest->Counter--;
			if (ioRequest->Error == 0)
				ioRequest->Error = error;
			endpoint->Head = head->std.Next;
			OSDCFlushRange(endpoint, sizeof(*endpoint));
			FreeMemory(head);
			if (ioRequest->Counter == 0)
				CleanupIORequest(ioRequest);

			head = MASK_PTR(swap_ptr(endpoint->Head), 0xfffffff0);
		}
		endpoint->Head = PTR_WITH_BITS(endpoint->Head, swap_u32(headFlags));
		OSDCFlushRange(endpoint, sizeof(*endpoint));
		OSAhbFlushTo(module->AHBDevice);
	}
}

/* Lets a halted endpoint go on. After a stall the device starts again with the
 * first data toggle, after another error it still expects the same one */
void ResumeEndpoint(OH1ModuleControl* module, OhciEndpointDescriptor* endpoint, bool isStalled)
{
	void* td = MASK_PTR(swap_ptr(endpoint->Head), isStalled ? ~(ED_H | ED_C) : ~ED_H);
	endpoint->Head = swap_ptr(td);
	OSDCFlushRange(endpoint, sizeof(*endpoint));
	OSAhbFlushTo(module->AHBDevice);
	printk("Cleared halt for ed: %p (headP = %p)\n", endpoint, td);
}

void CloseDevice(OH1ModuleControl* module, s8 deviceIndex)
{
	IpcMessage* removalMessage = Devices[deviceIndex].IpcMessage;

	CancelRequests(module, deviceIndex, 0);
	Devices[deviceIndex].IpcMessage = NULL;
	if (removalMessage != NULL)
		OSResourceReply(removalMessage, IPC_ENOENT);
}
