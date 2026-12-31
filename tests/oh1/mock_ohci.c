/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_ohci - the usb controller of /dev/usb/oh1

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

// This follows the OHCI 1.0a specification. Everything the driver shares with the controller is checked: a descriptor has to be
// in memory that is in use, so a descriptor that was freed too early is found

#include <string.h>

#include "communications.h"
#include "oh1/mock_ios.h"
#include "oh1/mock_ohci.h"
#include "runtime/test.h"

// the second address of the registers, see tests/armsim/armsim.c
#ifdef OHCI_TEST_OH0
#define REGISTERS            ((volatile OhciRegs*)0x0D058000)
#define RESUME_REQUESTS      ((volatile u32*)0x0D058200)
#else
#define REGISTERS            ((volatile OhciRegs*)0x0D068000)
#define RESUME_REQUESTS      ((volatile u32*)0x0D068200)
#endif

#define RESET_FRAMES         10
#define RESUME_FRAMES        18
#define RESUME_READY_FRAMES  10
#define MAX_LIST             0x40
#define NO_DELAY             7
#define POINTER_MASK         0xFFFFFFF0
#define PAGE_SIZE            0x1000u
#define PAGE(address)        ((u32)(address) / PAGE_SIZE)
#define DEFAULT_FRAME_LENGTH 0x2EDF

enum
{
	PidSetup = 0,
	PidOut = 1,
	PidIn = 2,
};

typedef struct
{
	UsbDevice* Device;
	u32 ResetFrames;
	u32 ResumeFrames;
} Port;

static Port Ports[CONTROLLER_MAX_PORTS];
static u8 PortCount;
static u32 Frame;
static OhciTransferDescriptor* DoneHead;
static u32 DoneDelay;
static bool IsBroken;
static u8 PowerOnTime = CONTROLLER_POWER_ON_TIME;

// The controller reads its registers and the endpoints at the start of a frame. What the driver turns off after that
// is still used until the next frame
typedef struct
{
	OhciEndpointDescriptor* Descriptor;
	u32 Head;
	bool IsSkipped;
} ActiveEndpoint;

static u32 ActiveControl;
static ActiveEndpoint ActiveEndpoints[3 * MAX_LIST];
static u32 ActiveEndpointCount;

static OhciHcca* GetHcca(void)
{
	return REGISTERS->Hcca;
}

// The controller stops after the first mistake of the driver
static bool CheckController(bool condition, const char* text)
{
	if (condition)
		return true;

	if (!IsBroken)
		TestCheck(false, text, __FILE__, __LINE__);
	IsBroken = true;
	return false;
}

u32 ControllerGetFrame(void)
{
	return Frame;
}

static void ResetRegisters(void)
{
	const u32 revision = REGISTERS->Revision;

	memset((void*)REGISTERS, 0, 0x54);
	REGISTERS->Revision = revision;
	REGISTERS->FrameInterrupt = DEFAULT_FRAME_LENGTH;
	REGISTERS->LowSpeedThresHold = 0x628;
	REGISTERS->RootHubDiscriptorA = (u32)PowerOnTime << RH_A_POTPGT_SHIFT | RH_A_NOCP | PortCount;
	DoneHead = NULL;
	DoneDelay = NO_DELAY;
	ActiveControl = 0;
}

void ControllerStart(u8 portCount)
{
	memset((void*)REGISTERS, 0, sizeof(*REGISTERS));
	memset(Ports, 0, sizeof(Ports));
	PortCount = portCount;
	Frame = 0;
	IsBroken = false;
	REGISTERS->Revision = 0x10;
	ResetRegisters();
}

void ControllerSetRevision(u32 revision)
{
	REGISTERS->Revision = revision;
}

void ControllerSetControl(u32 control)
{
	REGISTERS->Control = control;
}

void ControllerSetPowerOnTime(u8 time)
{
	PowerOnTime = time;
}

bool ControllerHasInterrupt(void)
{
	const u32 enabled = REGISTERS->EnableInterrupts;
	return (enabled & OHCI_INTR_MIE) && (enabled & REGISTERS->InterruptStatus & ~OHCI_INTR_MIE) != 0;
}

// ---- ports

static void SetPortStatus(u8 port, u32 clear, u32 set)
{
	const u32 status = REGISTERS->RootHubPortStatus[port];

	REGISTERS->RootHubPortStatus[port] = (status & ~clear) | set;
	if (set & ~status & 0xFFFF0000)
		REGISTERS->InterruptStatus |= OHCI_INTR_RHSC;
}

void ControllerConnect(u8 port, UsbDevice* device)
{
	CHECK(port < PortCount && Ports[port].Device == NULL);
	Ports[port] = (Port){ .Device = device };
	device->ReadyFrame = USB_ALWAYS;
}

void ControllerDisconnect(u8 port)
{
	CHECK(Ports[port].Device != NULL);
	Ports[port] = (Port){ 0 };
	SetPortStatus(port, RH_PS_CCS | RH_PS_PES | RH_PS_PSS | RH_PS_PRS | RH_PS_LSDA, RH_PS_CSC);
}

u32 ControllerGetPortStatus(u8 port)
{
	return REGISTERS->RootHubPortStatus[port];
}

void ControllerSetPortChange(u8 port, u32 change)
{
	SetPortStatus(port, 0, change);
	REGISTERS->InterruptStatus |= OHCI_INTR_RHSC;
}

static void RunPort(u8 index)
{
	Port* port = &Ports[index];
	const u32 status = REGISTERS->RootHubPortStatus[index];

	// a port without power does not see its device
	if (port->Device != NULL && (status & (RH_PS_PPS | RH_PS_CCS)) == RH_PS_PPS)
		SetPortStatus(index, 0, RH_PS_CCS | RH_PS_CSC | (port->Device->Type->IsLowSpeed ? RH_PS_LSDA : 0));

	if ((status & RH_PS_PRS) && port->ResetFrames++ == RESET_FRAMES)
	{
		port->ResetFrames = 0;
		SetPortStatus(index, RH_PS_PRS | RH_PS_PSS, RH_PS_PES | RH_PS_PRSC);
		UsbDeviceReset(port->Device);
	}

	if (RESUME_REQUESTS[index] != 0 && port->ResumeFrames++ == RESUME_FRAMES)
	{
		port->ResumeFrames = 0;
		RESUME_REQUESTS[index] = 0;
		SetPortStatus(index, RH_PS_PSS, RH_PS_PSSC);
		if (port->Device != NULL)
			port->Device->ReadyFrame = Frame + RESUME_READY_FRAMES;
	}
}

static UsbDevice* FindDevice(u32 address, bool isLowSpeed)
{
	UsbDevice* found = NULL;

	for (u8 index = 0; index < PortCount; index++)
	{
		const u32 status = REGISTERS->RootHubPortStatus[index];
		UsbDevice* device = Ports[index].Device;

		if (device != NULL && (status & (RH_PS_PES | RH_PS_PSS)) == RH_PS_PES && device->Address == address &&
		    device->Type->IsLowSpeed == isLowSpeed)
		{
			CheckController(found == NULL, "two devices have the same address");
			found = device;
		}
	}

	return found;
}

// ---- transfers

// A transfer knows its first and its last byte, so it can only cross the end of a page once
typedef struct
{
	u8* Current;
	u8* Last;
	u32 Length;
} Buffer;

static void CopyBuffer(Buffer* buffer, u8* packet, u32 length, bool toMemory)
{
	for (u32 index = 0; index < length; index++)
	{
		if (toMemory)
			*buffer->Current = packet[index];
		else
			packet[index] = *buffer->Current;

		const bool isEndOfPage = PAGE(buffer->Current + 1) != PAGE(buffer->Current) &&
		                         buffer->Current != buffer->Last;
		buffer->Current = isEndOfPage ? (u8*)(PAGE(buffer->Last) * PAGE_SIZE) : buffer->Current + 1;
	}
	buffer->Length -= length;
}

static u32 GetConditionCode(UsbAnswer answer)
{
	return answer == UsbStall ? TD_CC_STALL : answer == UsbBrokenPacket ? TD_CC_CRC : TD_DEVNOTRESP;
}

// Moves the data of a descriptor, the result is false when the device is not ready
static bool RunPackets(UsbDevice* device, u32 endpoint, u32 transfer, Buffer* buffer, u32* toggle, u32* conditionCode)
{
	const u32 packetSize = ED_GET(MPS, endpoint);
	const u8 number = (u8)ED_GET(EN, endpoint);
	const u32 direction = ED_GET(DIR, endpoint);
	const u32 pid = direction == 1 || direction == 2 ? direction : TD_GET(DP, transfer);
	u8 packet[0x400];

	CHECK(packetSize <= sizeof(packet));
	while (true)
	{
		u32 length = Min(buffer->Length, packetSize);
		UsbAnswer answer = UsbNoResponse;

		if (pid == PidIn)
		{
			u32 packetToggle = *toggle;
			length = packetSize;
			if (device != NULL)
				answer = UsbDeviceInPacket(device, number, packet, &length, &packetToggle);
			if (answer == UsbAck && packetToggle != *toggle)
			{
				*conditionCode = TD_CC_DATATOGGLEM;
				return true;
			}
			if (answer == UsbAck && length > buffer->Length)
			{
				*conditionCode = TD_DATAOVERRUN;
				return true;
			}
			if (answer == UsbAck)
				CopyBuffer(buffer, packet, length, true);
		}
		else if (device != NULL)
		{
			Buffer rest = *buffer;
			CopyBuffer(&rest, packet, length, false);
			answer = pid == PidSetup ? UsbDeviceSetupPacket(device, packet) :
			                           UsbDeviceOutPacket(device, number, packet, length, *toggle);
			if (answer == UsbAck)
				*buffer = rest;
		}

		if (answer == UsbNak)
			return false;
		if (answer != UsbAck)
		{
			*conditionCode = GetConditionCode(answer);
			return true;
		}

		*toggle ^= 1;
		*conditionCode = TD_CC_NOERROR;
		if (buffer->Length == 0)
			return true;
		if (length < packetSize)
		{
			if (!(transfer & TD_R))
				*conditionCode = TD_DATAUNDERRUN;
			return true;
		}
	}
}

static bool CheckEndpoint(OhciEndpointDescriptor* descriptor)
{
	return CheckController(((u32)descriptor & ~POINTER_MASK) == 0 && KernelIsAllocated(descriptor, sizeof(*descriptor)),
	                       "an endpoint descriptor is not in use");
}

static void ReadEndpoints(OhciEndpointDescriptor* endpoint)
{
	for (u32 count = 0; endpoint != NULL && CheckEndpoint(endpoint); count++)
	{
		if (!CheckController(count < MAX_LIST, "a list has no end"))
			return;

		ActiveEndpoints[ActiveEndpointCount++] =
		    (ActiveEndpoint){ .Descriptor = endpoint,
			                  .Head = (u32)swap_ptr(endpoint->Head),
			                  .IsSkipped = (swap_u32(endpoint->dw0) & ED_SKIP) != 0 };
		endpoint = swap_ptr(endpoint->Next);
	}
}

static ActiveEndpoint* FindActiveEndpoint(const OhciEndpointDescriptor* descriptor)
{
	for (u32 index = 0; index < ActiveEndpointCount; index++)
	{
		if (ActiveEndpoints[index].Descriptor == descriptor && !ActiveEndpoints[index].IsSkipped)
			return &ActiveEndpoints[index];
	}

	return NULL;
}

static void SetHead(OhciEndpointDescriptor* descriptor, ActiveEndpoint* active, u32 head)
{
	descriptor->Head = swap_ptr(head);
	if (active != NULL)
		active->Head = head;
}

// The result is true when the endpoint had something to do
static bool RunEndpoint(OhciEndpointDescriptor* descriptor)
{
	const u32 endpoint = swap_u32(descriptor->dw0);
	ActiveEndpoint* active = FindActiveEndpoint(descriptor);
	if ((endpoint & ED_SKIP) && active == NULL)
		return false;

	const u32 headField = endpoint & ED_SKIP ? active->Head : (u32)swap_ptr(descriptor->Head);
	OhciTransferDescriptor* transfer = (void*)(headField & POINTER_MASK);
	if ((headField & ED_H) || (u32)transfer == ((u32)swap_ptr(descriptor->Tail) & POINTER_MASK))
		return false;
	if (!CheckController(KernelIsAllocated(transfer, sizeof(*transfer)), "a transfer descriptor is not in use"))
		return false;
	CheckController((endpoint & ED_ISO) == 0, "an isochronous endpoint got a normal transfer");

	const u32 control = swap_u32(transfer->dw0);
	Buffer buffer = { swap_ptr(transfer->CurrentBuffer), swap_ptr(transfer->LastBuffer), 0 };
	if (buffer.Current != NULL)
	{
		buffer.Length = (u32)(buffer.Last - buffer.Current) + 1;
		if (PAGE(buffer.Current) != PAGE(buffer.Last))
			buffer.Length = PAGE_SIZE - (u32)buffer.Current % PAGE_SIZE + (u32)buffer.Last % PAGE_SIZE + 1;
	}

	u32 toggle = TD_GET(DT, control);
	const bool hasOwnToggle = (toggle & 2) != 0;
	toggle = hasOwnToggle ? toggle & 1 : (headField & ED_C) != 0;

	u32 conditionCode = TD_NOTACCESSED;
	UsbDevice* device = FindDevice(ED_GET(FA, endpoint), (endpoint & ED_LOWSPEED) != 0);
	const bool isFinished = RunPackets(device, endpoint, control, &buffer, &toggle, &conditionCode);

	transfer->CurrentBuffer = buffer.Length == 0 ? NULL : swap_ptr(buffer.Current);
	const u32 carry = toggle != 0 ? ED_C : 0;
	if (!isFinished)
	{
		if (hasOwnToggle)
			transfer->dw0 = swap_u32((control & ~((u32)TD_DT_MASK << TD_DT_SHIFT)) | TD_SET(DT, 2 | toggle));
		else
			SetHead(descriptor, active, (u32)transfer | carry);
		return true;
	}

	// put it on the list of finished transfers
	const u32 delay = conditionCode == TD_CC_NOERROR ? TD_GET(DI, control) : 0;
	const u32 next = (u32)swap_ptr(transfer->Next) & POINTER_MASK;
	transfer->dw0 = swap_u32((control & ~((u32)TD_CC_MASK << TD_CC_SHIFT)) | TD_SET(CC, conditionCode));
	transfer->Next = swap_ptr(DoneHead);
	DoneHead = transfer;
	if (delay < DoneDelay)
		DoneDelay = delay;
	SetHead(descriptor, active, next | carry | (conditionCode == TD_CC_NOERROR ? 0 : ED_H));
	return true;
}

static OhciEndpointDescriptor* GetPeriodicList(void)
{
	return swap_ptr(GetHcca()->InterruptTable[Frame % 32]);
}

static void RunPeriodicList(void)
{
	OhciEndpointDescriptor* endpoint = GetPeriodicList();

	while (endpoint != NULL && CheckEndpoint(endpoint))
	{
		RunEndpoint(endpoint);
		endpoint = swap_ptr(endpoint->Next);
	}
}

// The controller goes on where it stopped in the last frame, and starts again when there was something to do
static void RunList(u32 first, volatile u32* current, u32 filledFlag)
{
	// there is not always time for all endpoints
	for (u32 count = 0; count <= Frame % 3; count++)
	{
		if (*current == 0)
		{
			if (!(REGISTERS->CommandStatus & filledFlag))
				return;

			REGISTERS->CommandStatus &= ~filledFlag;
			*current = first;
			if (first == 0)
				return;
		}

		OhciEndpointDescriptor* endpoint = (void*)*current;
		if (!CheckEndpoint(endpoint))
			return;
		if (RunEndpoint(endpoint))
			REGISTERS->CommandStatus |= filledFlag;
		*current = (u32)swap_ptr(endpoint->Next);
	}
}

static void WriteDoneList(void)
{
	if (DoneDelay != 0 && DoneDelay != NO_DELAY)
	{
		DoneDelay--;
		return;
	}
	if (DoneDelay == NO_DELAY || (REGISTERS->InterruptStatus & OHCI_INTR_WDH))
		return;

	// the lowest bit is set when there is another interrupt
	const bool hasOther = (REGISTERS->InterruptStatus & REGISTERS->EnableInterrupts & ~OHCI_INTR_MIE) != 0;
	GetHcca()->HeadDone = swap_ptr((u32)DoneHead | hasOther);
	DoneHead = NULL;
	DoneDelay = NO_DELAY;
	REGISTERS->InterruptStatus |= OHCI_INTR_WDH;
}

void ControllerStartFrame(void)
{
	Frame++;
	if (REGISTERS->CommandStatus & OHCI_CS_HCR)
		ResetRegisters();

	for (u8 port = 0; port < PortCount; port++) RunPort(port);

	ActiveEndpointCount = 0;
	ActiveControl = REGISTERS->Control;
	if (IsBroken || OHCI_GET(CTRL_HCFS, ActiveControl) != OHCI_CTRL_HCFS_OPERATIONAL)
	{
		ActiveControl = 0;
		return;
	}

	WriteDoneList();
	REGISTERS->FrameNumber = Frame & 0xFFFF;
	GetHcca()->FrameNumber = swap_u16((u16)Frame);
	REGISTERS->InterruptStatus |= OHCI_INTR_SF;
	if (ActiveControl & OHCI_CTRL_PLE)
		ReadEndpoints(GetPeriodicList());
	if (ActiveControl & OHCI_CTRL_CLE)
		ReadEndpoints(REGISTERS->ControlHeadEndpoint);
	if (ActiveControl & OHCI_CTRL_BLE)
		ReadEndpoints(REGISTERS->BulkHeadEndpoint);
}

void ControllerRunTransfers(void)
{
	for (u32 index = 0; index < ActiveEndpointCount; index++)
		CheckEndpoint(ActiveEndpoints[index].Descriptor);

	if (ActiveControl & OHCI_CTRL_PLE)
		RunPeriodicList();
	if (ActiveControl & OHCI_CTRL_CLE)
		RunList((u32)REGISTERS->ControlHeadEndpoint, &REGISTERS->ControlCurrentEndpoint, OHCI_CS_CLF);
	if (ActiveControl & OHCI_CTRL_BLE)
		RunList((u32)REGISTERS->BulkHeadEndpoint, &REGISTERS->BulkCurrentEndpoint, OHCI_CS_BLF);
}
