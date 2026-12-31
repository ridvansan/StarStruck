/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	hardware - Hollywood EHCI USB 2.0 host controller register & schedule engine

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "ehci.h"

#ifdef EHCI_TEST_BUILD
extern void EhciMockWrite32(u32 reg, u32 val);
static inline void EhciRegWrite(u32 reg, u32 val)
{
	EhciMockWrite32(reg, val);
}
#else
static inline void EhciRegWrite(u32 reg, u32 val)
{
	write32(reg, val);
}
#endif

static inline u32 EhciRegRead(u32 reg)
{
	return read32(reg);
}

void EhciSleep(const EhciState* state, u32 microseconds)
{
	void* message;

	if (OSRestartTimer(state->TimerId, microseconds, 0) < 0)
		return;

	OSReceiveMessage(state->TimerQueueId, &message, 0);
	OSStopTimer(state->TimerId);
}

// Clears the interrupts that are active and returns them. A change of a port is remembered for the next scan
u32 EhciAcknowledgeStatus(EhciState* state)
{
	const u32 status = EhciRegRead(EHCI_REG_USBSTS) & EHCI_STS_CLEARABLE;

	EhciRegWrite(EHCI_REG_USBSTS, status);
	if (status & EHCI_STS_PCD)
		state->PortChange = true;
	return status;
}

static void SetInterruptQueue(EhciState* state, s32 queueId)
{
	if (state->InterruptQueueId != queueId && OSRegisterEventHandler(IRQ_EHCI, queueId, EHCI_MSG_IRQ) == IPC_SUCCESS)
		state->InterruptQueueId = queueId;
}

// While there is nothing to do the interrupt arrives together with the requests, so that a new device is noticed
void EhciWatchPorts(EhciState* state)
{
	SetInterruptQueue(state, state->QueueId);
	OSClearAndEnableEvent(IRQ_EHCI);
}

// During a transfer the interrupt has its own queue. False is returned when the controller stopped working
static bool WaitForInterrupt(EhciState* state)
{
	void* message;

	SetInterruptQueue(state, state->IrqQueueId);
	OSClearAndEnableEvent(IRQ_EHCI);
	if (OSReceiveMessage(state->IrqQueueId, &message, 0) != IPC_SUCCESS)
		return false;

	EhciAcknowledgeStatus(state);
	return (EhciRegRead(EHCI_REG_USBSTS) & EHCI_STS_HALTED) == 0;
}

static bool IsDeviceGone(const EhciDevice* device)
{
	return (EhciRegRead(EHCI_REG_PORTSC(device->Port)) & (EHCI_PORT_CCS | EHCI_PORT_CSC)) != EHCI_PORT_CCS;
}

// Waits until the last descriptor is done or an error stopped the queue. There are other reasons for an interrupt,
// so it does not mean that the transfer is over
static bool WaitForQh(EhciState* state, const EhciDevice* device, const EhciQh* qh, const EhciQtd* lastQtd)
{
	while (WaitForInterrupt(state))
	{
		OSAhbFlushFrom(AHB_EHCI);
		OSAhbFlushTo(AHB_STARLET);
		if ((EhciSwap32(lastQtd->Token) & EHCI_QTD_STS_ACTIVE) == 0 ||
		    (EhciSwap32(qh->Overlay.Token) & EHCI_QTD_STS_HALT) != 0)
			return true;

		// Nobody will ever answer
		if (IsDeviceGone(device))
			return false;
	}
	return false;
}

static void InitializeQtd(EhciQtd* qtd, const EhciQtd* next, u32 token, const void* data, u32 length)
{
	memset(qtd, 0, sizeof(*qtd));
	qtd->NextQtd = EhciSwap32(next == NULL ? EHCI_LINK_TERMINATE : OSVirtualToPhysical((u32)next));
	qtd->AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	qtd->Token = EhciSwap32(token | EHCI_QTD_STS_ACTIVE | EHCI_QTD_CERR(3) | EHCI_QTD_BYTES(length));
	if (length == 0)
		return;

	const u32 address = OSVirtualToPhysical((u32)data);
	u32 page = (address & ~(EHCI_PAGE_SIZE - 1U)) + EHCI_PAGE_SIZE;
	qtd->Buffer[0] = EhciSwap32(address);
	for (u32 i = 1; i < EHCI_QTD_PAGES && page < address + length; i++, page += EHCI_PAGE_SIZE)
		qtd->Buffer[i] = EhciSwap32(page);
}

static u32 GetTransferredSize(const EhciQtd* qtd, u32 length)
{
	const u32 remaining = (EhciSwap32(qtd->Token) >> 16) & 0x7FFFU;
	return remaining <= length ? length - remaining : 0U;
}

static void InitializeQh(EhciQh* qh, const EhciDevice* device, u8 endpoint, u16 maxPacket, const EhciQtd* firstQtd)
{
	memset(qh, 0, sizeof(*qh));
	qh->EpChar = EhciSwap32(device->Address | ((u32)(endpoint & USB_ENDPOINT_NUMBER_MASK) << 8) | EHCI_QH_HIGH_SPEED |
	                        ((u32)(maxPacket & USB_ENDPOINT_MAXP_MASK) << 16));
	qh->EpCap = EhciSwap32(EHCI_QH_MULT(1));
	qh->Overlay.NextQtd = EhciSwap32(OSVirtualToPhysical((u32)firstQtd));
	qh->Overlay.AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
}

// Runs the work queue head on the asynchronous schedule, for control and bulk transfers
static bool RunAsyncQh(EhciState* state, const EhciDevice* device, const EhciQtd* lastQtd)
{
	EhciQh* head = state->AsyncHeadQh;
	EhciQh* work = state->WorkQh;
	const u32 headLink = EhciSwap32(OSVirtualToPhysical((u32)head) | EHCI_LINK_TYPE_QH);

	work->HorizontalLink = headLink;
	OSAhbFlushFrom(AHB_STARLET);
	head->HorizontalLink = EhciSwap32(OSVirtualToPhysical((u32)work) | EHCI_LINK_TYPE_QH);
	OSAhbFlushFrom(AHB_STARLET);
	OSAhbFlushTo(AHB_EHCI);

	const bool isFinished = WaitForQh(state, device, work, lastQtd);

	// The controller can still use the queue head after it was removed. It tells when it has forgotten about it
	head->HorizontalLink = headLink;
	OSAhbFlushFrom(AHB_STARLET);
	OSAhbFlushTo(AHB_EHCI);
	EhciRegWrite(EHCI_REG_USBCMD, EhciRegRead(EHCI_REG_USBCMD) | EHCI_CMD_IAAD);
	for (u32 tries = 0; tries < EHCI_MAX_TRIES && (EhciAcknowledgeStatus(state) & EHCI_STS_IAA) == 0; tries++)
		EhciSleep(state, EHCI_MICROFRAME);

	return isFinished;
}

static void SetPeriodicSchedule(const EhciState* state, bool enabled)
{
	const u32 command = EhciRegRead(EHCI_REG_USBCMD);

	EhciRegWrite(EHCI_REG_USBCMD, enabled ? command | EHCI_CMD_PSE : command & ~EHCI_CMD_PSE);

	// The change happens at the start of a frame
	for (u32 tries = 0; tries < EHCI_MAX_TRIES; tries++)
	{
		if (((EhciRegRead(EHCI_REG_USBSTS) & EHCI_STS_PSS) != 0) == enabled)
			break;
		EhciSleep(state, EHCI_MICROFRAME);
	}
}

// Runs the interrupt queue head on the periodic schedule, in the first microframe of every 8th frame
static bool RunPeriodicQh(EhciState* state, const EhciDevice* device, const EhciQtd* lastQtd)
{
	EhciQh* qh = state->IntrQh;
	u32* periodic = (u32*)EHCI_PERIODIC_BASE;

	qh->HorizontalLink = EhciSwap32(EHCI_LINK_TERMINATE);
	qh->EpCap |= EhciSwap32(EHCI_QH_SMASK(0x01));
	for (u32 i = 0; i < EHCI_PERIODIC_FRAMES; i += 8)
		periodic[i] = EhciSwap32(OSVirtualToPhysical((u32)qh) | EHCI_LINK_TYPE_QH);
	OSAhbFlushFrom(AHB_STARLET);
	OSAhbFlushTo(AHB_EHCI);

	SetPeriodicSchedule(state, true);
	const bool isFinished = WaitForQh(state, device, qh, lastQtd);
	SetPeriodicSchedule(state, false);

	for (u32 i = 0; i < EHCI_PERIODIC_FRAMES; i += 8)
		periodic[i] = EhciSwap32(EHCI_LINK_TERMINATE);
	OSAhbFlushFrom(AHB_STARLET);
	OSAhbFlushTo(AHB_EHCI);
	return isFinished;
}

// A transaction that failed and worked with a retry leaves its error bit behind, only a halted queue is an error
static s32 GetQhResult(const EhciQh* qh)
{
	const u32 token = EhciSwap32(qh->Overlay.Token);
	if ((token & EHCI_QTD_STS_HALT) == 0)
		return IPC_SUCCESS;

	// A stall stops the queue at once, there are retries left
	const bool isStall = (token & EHCI_QTD_STS_BABBLE) == 0 && (token & EHCI_QTD_CERR(3)) != 0;
	return isStall ? EHCI_ERR_STALL : EHCI_ERR_IO;
}

// Every endpoint and its device count the packets with one bit. It has to be kept from one transfer to the next, a
// packet with the wrong one is ignored
static bool GetToggle(const EhciDevice* device, u8 endpoint)
{
	const u16 toggles = (endpoint & USB_ENDPOINT_DIR_MASK) ? device->TogglesIn : device->TogglesOut;
	return (toggles & (1U << (endpoint & USB_ENDPOINT_NUMBER_MASK))) != 0;
}

static void SetToggle(EhciDevice* device, u8 endpoint, bool toggle)
{
	u16* toggles = (endpoint & USB_ENDPOINT_DIR_MASK) ? &device->TogglesIn : &device->TogglesOut;
	const u16 bit = (u16)(1U << (endpoint & USB_ENDPOINT_NUMBER_MASK));
	*toggles = (u16)(toggle ? *toggles | bit : *toggles & ~bit);
}

// These requests make the device count from the start again
static void ResetToggles(EhciDevice* device, const u8 setup[8])
{
	if (setup[0] == (USB_TYPE_STANDARD | USB_RECIP_ENDPOINT) && setup[1] == USB_REQ_CLEAR_FEATURE &&
	    setup[2] == USB_ENDPOINT_HALT)
	{
		SetToggle(device, setup[4], false);
	}
	else if ((setup[0] == (USB_TYPE_STANDARD | USB_RECIP_DEVICE) && setup[1] == USB_REQ_SET_CONFIGURATION) ||
	         (setup[0] == (USB_TYPE_STANDARD | USB_RECIP_INTERFACE) && setup[1] == USB_REQ_SET_INTERFACE))
	{
		// Which endpoints an interface has is not known here, almost all devices have only one
		device->TogglesIn = 0;
		device->TogglesOut = 0;
	}
}

// The result includes the 8 bytes of the setup packet
s32 EhciControlTransfer(EhciState* state, EhciDevice* device, const u8 setup[8], void* data, u16 length)
{
	EhciQtd* setupQtd = &state->QtdPool[0];
	EhciQtd* dataQtd = &state->QtdPool[1];
	EhciQtd* statusQtd = &state->QtdPool[2];
	const bool isIn = (setup[0] & USB_DIR_IN) != 0;
	const bool hasData = length != 0 && data != NULL;

	if (length > EHCI_QTD_MAX_SIZE)
		return IPC_EINVAL;

	memcpy(state->SetupBuffer, setup, USB_SETUP_SIZE);
	OSDCFlushRange(state->SetupBuffer, USB_SETUP_SIZE);
	if (hasData && isIn)
		OSDCInvalidateRange(data, length);
	else if (hasData)
		OSDCFlushRange(data, length);

	// The status goes in the other direction. Setup has the first data toggle, the other two start with the second one
	InitializeQtd(setupQtd, hasData ? dataQtd : statusQtd, EHCI_QTD_PID_SETUP, state->SetupBuffer, USB_SETUP_SIZE);
	if (hasData)
		InitializeQtd(dataQtd, statusQtd, EHCI_QTD_DT | (isIn ? EHCI_QTD_PID_IN : EHCI_QTD_PID_OUT), data, length);
	InitializeQtd(statusQtd, NULL,
	              EHCI_QTD_DT | EHCI_QTD_IOC | (hasData && isIn ? EHCI_QTD_PID_OUT : EHCI_QTD_PID_IN), NULL, 0);

	InitializeQh(state->WorkQh, device, 0, device->MaxPacket0, setupQtd);
	state->WorkQh->EpChar |= EhciSwap32(EHCI_QH_TOGGLE_FROM_QTD);
	if (!RunAsyncQh(state, device, statusQtd))
		return EHCI_ERR_IO;

	const s32 ret = GetQhResult(state->WorkQh);
	if (ret != IPC_SUCCESS)
		return ret;

	ResetToggles(device, setup);
	if (!hasData)
		return USB_SETUP_SIZE;

	if (isIn)
		OSDCInvalidateRange(data, length);
	return (s32)(USB_SETUP_SIZE + GetTransferredSize(dataQtd, length));
}

// Moves as much as fits in one descriptor
static s32 TransferPart(EhciState* state, EhciDevice* device, u8 endpoint, u16 maxPacket, bool isPeriodic, void* data,
                        u32 length)
{
	EhciQh* qh = isPeriodic ? state->IntrQh : state->WorkQh;
	EhciQtd* qtd = &state->QtdPool[0];
	const bool isIn = (endpoint & USB_ENDPOINT_DIR_MASK) != 0;

	if (length != 0 && isIn)
		OSDCInvalidateRange(data, length);
	else if (length != 0)
		OSDCFlushRange(data, length);

	InitializeQtd(qtd, NULL, EHCI_QTD_IOC | (isIn ? EHCI_QTD_PID_IN : EHCI_QTD_PID_OUT), data, length);
	InitializeQh(qh, device, endpoint, maxPacket, qtd);
	qh->Overlay.Token = EhciSwap32(GetToggle(device, endpoint) ? EHCI_QTD_DT : 0U);

	const bool isFinished = isPeriodic ? RunPeriodicQh(state, device, qtd) : RunAsyncQh(state, device, qtd);
	SetToggle(device, endpoint, (EhciSwap32(qh->Overlay.Token) & EHCI_QTD_DT) != 0);
	if (!isFinished)
		return EHCI_ERR_IO;

	const s32 ret = GetQhResult(qh);
	if (ret != IPC_SUCCESS)
		return ret;

	if (length != 0 && isIn)
		OSDCInvalidateRange(data, length);
	return (s32)GetTransferredSize(qtd, length);
}

// Ends early when the device sends less than it was asked for
static s32 TransferData(EhciState* state, EhciDevice* device, u8 endpoint, u16 maxPacket, bool isPeriodic, void* data,
                        u32 length)
{
	u32 transferred = 0;
	u32 size;
	s32 ret;

	if (data == NULL && length != 0)
		return IPC_EINVAL;

	do
	{
		size = length - transferred;
		if (size > EHCI_QTD_MAX_SIZE)
			size = EHCI_QTD_MAX_SIZE;

		ret = TransferPart(state, device, endpoint, maxPacket, isPeriodic, (u8*)data + transferred, size);
		if (ret < 0)
			return ret;
		transferred += (u32)ret;
	} while ((u32)ret == size && transferred < length);

	return (s32)transferred;
}

s32 EhciBulkTransfer(EhciState* state, EhciDevice* device, u8 endpoint, void* data, u16 length)
{
	return TransferData(state, device, endpoint, EHCI_BULK_MAX_PACKET, false, data, length);
}

s32 EhciInterruptTransfer(EhciState* state, EhciDevice* device, u8 endpoint, void* data, u16 length)
{
	return TransferData(state, device, endpoint, EHCI_INTERRUPT_MAX_PACKET, true, data, length);
}

static void DetachPortDevice(EhciState* state, u8 port)
{
	for (u32 i = 0; i < EHCI_MAX_DEVICES; i++)
	{
		EhciDevice* dev = &state->Devices[i];
		if (!dev->Connected || dev->Port != port)
			continue;

		dev->Connected = false;
		if (dev->RemovalHook != NULL)
		{
			IpcMessage* hook = dev->RemovalHook;
			dev->RemovalHook = NULL;
			OSResourceReply(hook, IPC_SUCCESS);
		}
	}
}

static EhciDevice* FindFreeDeviceSlot(EhciState* state)
{
	for (u32 i = 0; i < EHCI_MAX_DEVICES; i++)
	{
		if (!state->Devices[i].Connected)
			return &state->Devices[i];
	}
	return NULL;
}

static bool IsPortInUse(const EhciState* state, u8 port)
{
	for (u32 i = 0; i < EHCI_MAX_DEVICES; i++)
	{
		if (state->Devices[i].Connected && state->Devices[i].Port == port)
			return true;
	}
	return false;
}

// Changes bits of a port, without clearing the ones that report a change
static void UpdatePort(u8 port, u32 clear, u32 set)
{
	const u32 status = EhciRegRead(EHCI_REG_PORTSC(port));
	EhciRegWrite(EHCI_REG_PORTSC(port), (status & ~(clear | EHCI_PORT_W1C_BITS)) | set);
}

static void WaitForPortBit(const EhciState* state, u8 port, u32 bit)
{
	for (u32 tries = 0; tries < EHCI_MAX_TRIES && (EhciRegRead(EHCI_REG_PORTSC(port)) & bit) != 0; tries++)
		EhciSleep(state, EHCI_FRAME);
}

// The device needs some time for every step. Afterwards the port is only enabled for a high speed device
static void ResetPort(const EhciState* state, u8 port)
{
	UpdatePort(port, EHCI_PORT_PE, EHCI_PORT_RESET);
	EhciSleep(state, EHCI_RESET_TIME);
	UpdatePort(port, EHCI_PORT_RESET, 0);
	WaitForPortBit(state, port, EHCI_PORT_RESET);
	EhciSleep(state, EHCI_RECOVERY_TIME);
	UpdatePort(port, 0, EHCI_PORT_CSC);
}

// Returns the number of bytes the device sent
static s32 GetDescriptor(EhciState* state, EhciDevice* device, u8 type, void* descriptor, u8 size)
{
	const u8 setup[USB_SETUP_SIZE] = { USB_DIR_IN | USB_TYPE_STANDARD | USB_RECIP_DEVICE,
		                               USB_REQ_GET_DESCRIPTOR,
		                               0,
		                               type,
		                               0,
		                               0,
		                               size,
		                               0 };
	u8* buffer = state->SetupBuffer + EHCI_DESCRIPTOR_OFFSET;

	memset(buffer, 0, size);
	const s32 ret = EhciControlTransfer(state, device, setup, buffer, size);
	memcpy(descriptor, buffer, size);
	return ret < 0 ? ret : ret - USB_SETUP_SIZE;
}

static s32 SetDeviceValue(EhciState* state, EhciDevice* device, u8 request, u8 value)
{
	const u8 setup[USB_SETUP_SIZE] = { USB_DIR_OUT | USB_TYPE_STANDARD | USB_RECIP_DEVICE, request, value };
	return EhciControlTransfer(state, device, setup, NULL, 0);
}

static bool ConfigureDevice(EhciState* state, EhciDevice* device)
{
	UsbDeviceDescriptor deviceDescriptor;
	UsbConfigurationDescriptor configuration;
	UsbInterfaceDescriptor interface;
	u8 descriptors[USB_DT_CONFIG_SIZE + USB_DT_INTERFACE_SIZE];

	if (++state->LastAddress > EHCI_MAX_ADDRESS)
		state->LastAddress = 1;
	if (SetDeviceValue(state, device, USB_REQ_SET_ADDRESS, state->LastAddress) < 0)
		return false;

	device->Address = state->LastAddress;
	EhciSleep(state, EHCI_RECOVERY_TIME);

	if (GetDescriptor(state, device, USB_DT_DEVICE, &deviceDescriptor, sizeof(deviceDescriptor)) <
	    (s32)sizeof(deviceDescriptor))
		return false;

	// The first interface comes directly behind the configuration
	if (GetDescriptor(state, device, USB_DT_CONFIG, descriptors, sizeof(descriptors)) < USB_DT_CONFIG_SIZE)
		return false;
	memcpy(&configuration, descriptors, USB_DT_CONFIG_SIZE);
	memcpy(&interface, descriptors + USB_DT_CONFIG_SIZE, USB_DT_INTERFACE_SIZE);

	if (deviceDescriptor.MaxPacketSize0 != 0)
		device->MaxPacket0 = deviceDescriptor.MaxPacketSize0;
	if (SetDeviceValue(state, device, USB_REQ_SET_CONFIGURATION, configuration.ConfigurationValue) < 0)
		return false;

	// Most devices, like all flash drives, leave it to their interfaces to tell what they are
	device->InterfaceClass = deviceDescriptor.DeviceClass;
	if (device->InterfaceClass == 0 && interface.DescriptorType == USB_DT_INTERFACE)
		device->InterfaceClass = interface.InterfaceClass;
	device->VendorId = EhciSwap16(deviceDescriptor.VendorId);
	device->ProductId = EhciSwap16(deviceDescriptor.ProductId);
	return true;
}

static void EnumeratePort(EhciState* state, u8 port)
{
	const u32 status = EhciRegRead(EHCI_REG_PORTSC(port));
	if ((status & EHCI_PORT_CCS) == 0)
		return;

	// A low speed device can be recognized without a reset. The USB 1.1 controllers take care of slower devices
	if ((status & EHCI_PORT_LS_MASK) == EHCI_PORT_LS_KSTATE)
	{
		UpdatePort(port, 0, EHCI_PORT_OWNER);
		return;
	}

	ResetPort(state, port);
	const u32 connection = EhciRegRead(EHCI_REG_PORTSC(port)) & (EHCI_PORT_CCS | EHCI_PORT_PE);
	if (connection != (EHCI_PORT_CCS | EHCI_PORT_PE))
	{
		if (connection & EHCI_PORT_CCS)
			UpdatePort(port, 0, EHCI_PORT_OWNER);
		return;
	}

	EhciDevice* device = FindFreeDeviceSlot(state);
	if (device == NULL)
		return;

	memset(device, 0, sizeof(*device));
	device->Port = port;
	device->MaxPacket0 = EHCI_CONTROL_MAX_PACKET;
	device->Connected = ConfigureDevice(state, device);
}

void EhciScanPorts(EhciState* state)
{
	bool isDebounced = false;

	// Whatever changes from now on needs another scan
	state->PortChange = false;

	for (u8 port = 0; port < state->PortCount; port++)
	{
		const u32 status = EhciRegRead(EHCI_REG_PORTSC(port));
		UpdatePort(port, 0, status & EHCI_PORT_W1C_BITS);

		// The device that was there is gone when the connection changed, even if there is one again. It is
		// also gone for us when the controller disabled its port
		if ((status & (EHCI_PORT_CCS | EHCI_PORT_CSC | EHCI_PORT_PE)) != (EHCI_PORT_CCS | EHCI_PORT_PE))
			DetachPortDevice(state, port);

		if ((status & EHCI_PORT_CCS) == 0 || (status & EHCI_PORT_OWNER) != 0 || IsPortInUse(state, port))
			continue;

		// While a plug goes in the contact comes and goes
		if (!isDebounced)
			EhciSleep(state, EHCI_DEBOUNCE_TIME);
		isDebounced = true;
		EnumeratePort(state, port);
	}
}

s32 EhciHardwareInit(EhciState* state)
{
	// Without its bit the interrupt of the controller does not get out
	EhciRegWrite(EHCI_REG_CHICKEN,
	             EhciRegRead(EHCI_REG_CHICKEN) | EHCI_CHICKENBITS_INIT | EHCI_CHICKENBITS_INTERRUPT);

	u32 hcs = EhciRegRead(EHCI_REG_HCSPARAMS);
	u8 ports = (u8)(hcs & 0x0FU);
	if (ports == 0 || ports > EHCI_MAX_PORTS)
		ports = EHCI_MAX_PORTS;
	state->PortCount = ports;

	// Stop controller and issue Host Controller Reset
	EhciRegWrite(EHCI_REG_USBCMD, EhciRegRead(EHCI_REG_USBCMD) & ~EHCI_CMD_RUN);
	EhciRegWrite(EHCI_REG_USBCMD, EHCI_CMD_RESET);
	for (u32 tries = 0; tries < 10000; tries++)
	{
		if ((EhciRegRead(EHCI_REG_USBCMD) & EHCI_CMD_RESET) == 0)
			break;
	}
	if ((EhciRegRead(EHCI_REG_USBCMD) & EHCI_CMD_RESET) != 0)
		return IPC_NOTREADY;

	// Initialize periodic frame list (all terminated)
	u32* periodic = (u32*)EHCI_PERIODIC_BASE;
	for (u32 i = 0; i < EHCI_PERIODIC_FRAMES; i++)
		periodic[i] = EhciSwap32(EHCI_LINK_TERMINATE);

	// Initialize sentinel Async Head QH (H=1, self-linked, inactive overlay)
	state->AsyncHeadQh = (EhciQh*)EHCI_QH_POOL_BASE;
	state->WorkQh = state->AsyncHeadQh + 1;
	state->IntrQh = state->AsyncHeadQh + 2;
	state->QtdPool = (EhciQtd*)EHCI_QTD_POOL_BASE;
	state->SetupBuffer = (u8*)EHCI_SETUP_BUF_BASE;

	u32 headPhys = OSVirtualToPhysical((u32)state->AsyncHeadQh);
	memset(state->AsyncHeadQh, 0, sizeof(EhciQh));
	state->AsyncHeadQh->HorizontalLink = EhciSwap32(headPhys | EHCI_LINK_TYPE_QH);
	state->AsyncHeadQh->EpChar = EhciSwap32(1U << 15); // H (Head of Reclamation List)
	state->AsyncHeadQh->Overlay.NextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	state->AsyncHeadQh->Overlay.AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	state->AsyncHeadQh->Overlay.Token = EhciSwap32(EHCI_QTD_STS_HALT);

	OSAhbFlushFrom(AHB_STARLET);

	EhciRegWrite(EHCI_REG_CTRLDSSEG, 0);
	EhciRegWrite(EHCI_REG_PERIODIC, OSVirtualToPhysical(EHCI_PERIODIC_BASE));
	EhciRegWrite(EHCI_REG_ASYNCLIST, headPhys);
	EhciRegWrite(EHCI_REG_USBSTS, EHCI_STS_CLEARABLE);
	EhciRegWrite(EHCI_REG_USBINTR, EHCI_STS_INT | EHCI_STS_ERR | EHCI_STS_PCD | EHCI_STS_HSE);
	EhciRegWrite(EHCI_REG_USBCMD, EHCI_CMD_RUN | EHCI_CMD_ASE | EHCI_CMD_ITC(1));
	EhciRegWrite(EHCI_REG_CONFIGFLAG, 1U);

	// Power on all root hub ports
	for (u8 port = 0; port < state->PortCount; port++)
		UpdatePort(port, 0, EHCI_PORT_POWER);

	return IPC_SUCCESS;
}

s32 EhciSuspendPort(EhciState* state, u8 port)
{
	if (port >= state->PortCount)
		return IPC_EINVAL;
	UpdatePort(port, 0, EHCI_PORT_SUSPEND);
	return IPC_SUCCESS;
}

s32 EhciResumePort(EhciState* state, u8 port)
{
	if (port >= state->PortCount)
		return IPC_EINVAL;

	// Only a suspended port can be woken up
	if ((EhciRegRead(EHCI_REG_PORTSC(port)) & EHCI_PORT_SUSPEND) == 0)
		return IPC_SUCCESS;

	UpdatePort(port, 0, EHCI_PORT_RESUME);
	EhciSleep(state, EHCI_RESUME_TIME);
	UpdatePort(port, EHCI_PORT_RESUME, 0);
	WaitForPortBit(state, port, EHCI_PORT_RESUME | EHCI_PORT_SUSPEND);
	EhciSleep(state, EHCI_RECOVERY_TIME);
	return IPC_SUCCESS;
}

u32 EhciReadHubParams(void)
{
	return EhciRegRead(EHCI_REG_HCSPARAMS);
}

u32 EhciReadPortStatus(u8 port)
{
	return EhciRegRead(EHCI_REG_PORTSC(port));
}

void EhciWritePortStatus(u8 port, u32 value)
{
	EhciRegWrite(EHCI_REG_PORTSC(port), value);
}
