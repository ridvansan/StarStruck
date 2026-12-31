/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ehci_test - unit tests for EHCI (/dev/usb/ehc) with a mock EHCI 1.0 controller

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/ehci.h>
#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/ipc.h>
#include <ios/syscalls.h>
#include <string.h>

#include "runtime/test.h"

u32 EhciMockRegs[0x40] ALIGNED(32);
u8 EhciMockDmaPool[0x2000] ALIGNED(4096);

#include "ehci.h"

// ---- Mock EHCI 1.0 controller & USB 2.0 High-Speed devices ----

typedef struct
{
	bool IsHighSpeed;
	u8 Address;
	u8 Configuration;
	u16 TogglesIn;
	u16 TogglesOut;
	u32 ResetStart;
	u32 ResetEnd; // The controller ends a reset later than it is told to
	u32 ReadyTime;
} MockDevice;

static MockDevice MockDevices[EHCI_MAX_PORTS];
static u8 MockBulkStore[0xC000];
static u32 MockBulkStoreLen;
static u32 MockTransfers;
static u32 MockLostPackets; // Packets with a data toggle that the other side did not expect

// What goes wrong in the next transfers
static bool MockForceStall;
static bool MockStallData;
static bool MockNoAnswer;
static bool MockRetry;
static bool MockUnplug;
static bool MockPlugOther;

static u32 MockTime;
static bool MockTimerRunning;
static u32 MockTimerEnd;
static s32 MockInterruptQueue;
static bool MockInterruptEnabled;
static bool MockQhInUse;
static u32 MockSentMessages;

static s32 LastReplyResult;
static IpcMessage* LastReplyMessage;
static u32 ReplyCount;
static s32 NextQueueId;

static EhciState State;

static u32 ReadRegOff(u32 off)
{
	return EhciMockRegs[off / sizeof(u32)];
}

static void WriteRegOff(u32 off, u32 val)
{
	EhciMockRegs[off / sizeof(u32)] = val;
}

static void SetStatus(u32 bits)
{
	WriteRegOff(0x14, ReadRegOff(0x14) | bits);
}

static void Plug(u32 port, bool isHighSpeed)
{
	memset(&MockDevices[port], 0, sizeof(MockDevices[port]));
	MockDevices[port].IsHighSpeed = isHighSpeed;
	WriteRegOff(0x54 + port * 4U, EHCI_PORT_CCS | EHCI_PORT_CSC | EHCI_PORT_POWER);
	SetStatus(EHCI_STS_PCD);
}

static void Unplug(u32 port)
{
	WriteRegOff(0x54 + port * 4U, EHCI_PORT_CSC | EHCI_PORT_POWER);
	SetStatus(EHCI_STS_PCD);
}

void EhciMockWrite32(u32 reg, u32 val)
{
	u32 off = reg - EHCI_HW_BASE;

	// USBCMD: self-clearing HCRESET, the doorbell is answered at once, the periodic schedule reports its state
	if (off == 0x10)
	{
		if (val & EHCI_CMD_IAAD)
		{
			MockQhInUse = false;
			SetStatus(EHCI_STS_IAA);
		}
		WriteRegOff(0x14, (ReadRegOff(0x14) & ~EHCI_STS_PSS) | ((val & EHCI_CMD_PSE) ? EHCI_STS_PSS : 0U));
		WriteRegOff(off, val & ~(EHCI_CMD_RESET | EHCI_CMD_IAAD));
		return;
	}

	// USBSTS: W1C on status interrupt bits [5:0]
	if (off == 0x14)
	{
		WriteRegOff(off, ReadRegOff(off) & ~(val & 0x3FU));
		return;
	}

	// PORTSC[0..3]: W1C on CSC/PEC/OCC, software can turn off a port but not turn it on
	if (off >= 0x54 && off < 0x54 + EHCI_MAX_PORTS * 4U)
	{
		MockDevice* device = &MockDevices[(off - 0x54) / 4U];
		const u32 cur = ReadRegOff(off);
		const u32 readOnly = EHCI_PORT_CCS | EHCI_PORT_LS_MASK;
		u32 next = (cur & readOnly) | (val & ~(readOnly | EHCI_PORT_W1C_BITS | EHCI_PORT_PE));
		next |= (cur & EHCI_PORT_W1C_BITS) & ~val;
		next |= cur & val & EHCI_PORT_PE;

		if ((cur & EHCI_PORT_RESET) == 0 && (val & EHCI_PORT_RESET) != 0)
		{
			device->ResetStart = MockTime;
			device->ResetEnd = 0;
		}
		else if ((cur & EHCI_PORT_RESET) != 0 && (val & EHCI_PORT_RESET) == 0)
		{
			device->ResetEnd = MockTime + 1500;
			next |= EHCI_PORT_RESET;
		}
		WriteRegOff(off, next);
		return;
	}

	WriteRegOff(off, val);
}

static void AdvanceTime(u32 microseconds)
{
	MockTime += microseconds;
	for (u32 port = 0; port < EHCI_MAX_PORTS; port++)
	{
		MockDevice* device = &MockDevices[port];
		const u32 status = ReadRegOff(0x54 + port * 4U);
		if ((status & EHCI_PORT_RESET) == 0 || device->ResetEnd == 0 || MockTime < device->ResetEnd)
			continue;

		// A device needs a reset of 50 ms, and 10 ms afterwards to get ready
		CHECK(device->ResetEnd - device->ResetStart >= 50000U);
		device->ReadyTime = device->ResetEnd + 10000U;
		device->Address = 0;
		device->Configuration = 0;
		device->TogglesIn = 0;
		device->TogglesOut = 0;
		WriteRegOff(0x54 + port * 4U,
		            (status & ~EHCI_PORT_RESET) | (device->IsHighSpeed ? EHCI_PORT_PE : 0U));
	}
}

static MockDevice* FindDevice(u8 address)
{
	for (u32 port = 0; port < EHCI_MAX_PORTS; port++)
	{
		const u32 needed = EHCI_PORT_CCS | EHCI_PORT_PE;
		if ((ReadRegOff(0x54 + port * 4U) & (needed | EHCI_PORT_OWNER)) == needed &&
		    MockDevices[port].Address == address && MockTime >= MockDevices[port].ReadyTime)
			return &MockDevices[port];
	}
	return NULL;
}

static u32 AnswerRequest(const u8 setup[8], u8* data, u32 length)
{
	static const u8 configuration[] = {
		9, USB_DT_CONFIG,    32, 0, 1, 3, 0, 0x80, 50,                         // configuration 3
		9, USB_DT_INTERFACE, 0,  0, 2, USB_DEVICE_CLASS_MASS_STORAGE, 6, 0x50, 0,
	};
	UsbDeviceDescriptor device;
	const u8* answer = NULL;
	u32 size = length;

	if (setup[1] == USB_REQ_GET_DESCRIPTOR && setup[3] == USB_DT_DEVICE)
	{
		memset(&device, 0, sizeof(device));
		device.Length = sizeof(device);
		device.DescriptorType = USB_DT_DEVICE;
		device.USB = EhciSwap16(0x0200);
		device.MaxPacketSize0 = 64;
		device.VendorId = EhciSwap16(0x0781); // SanDisk
		device.ProductId = EhciSwap16(0x5567);
		device.NumberOfConfigurations = 1;
		answer = (const u8*)&device;
		size = sizeof(device);
	}
	else if (setup[1] == USB_REQ_GET_DESCRIPTOR && setup[3] == USB_DT_CONFIG)
	{
		answer = configuration;
		size = sizeof(configuration);
	}

	if (size > length)
		size = length;
	for (u32 i = 0; i < size; i++)
		data[i] = answer != NULL ? answer[i] : (u8)(0xA0 + i);
	return size;
}

// The packets of one descriptor of a bulk or interrupt endpoint, returns the next data toggle of the controller
static bool MoveData(MockDevice* device, u8 endpoint, bool isIn, u32 maxPacket, bool toggle, u8* data, u32* length)
{
	u16* toggles = isIn ? &device->TogglesIn : &device->TogglesOut;
	const u16 bit = (u16)(1U << endpoint);
	u32 size = *length;

	if (isIn && size > MockBulkStoreLen)
		size = MockBulkStoreLen;

	const u32 packets = size == 0 ? 1U : (size + maxPacket - 1U) / maxPacket;
	if (((*toggles & bit) != 0) != toggle)
	{
		MockLostPackets++;
	}
	else if (isIn)
	{
		memcpy(data, MockBulkStore, size);
		MockBulkStoreLen -= size;
		for (u32 i = 0; i < MockBulkStoreLen; i++)
			MockBulkStore[i] = MockBulkStore[i + size];
	}
	else
	{
		CHECK(MockBulkStoreLen + size <= sizeof(MockBulkStore));
		memcpy(MockBulkStore + MockBulkStoreLen, data, size);
		MockBulkStoreLen += size;
	}

	if (packets & 1U)
	{
		*toggles ^= bit;
		toggle = !toggle;
	}
	*length -= size;
	return toggle;
}

static void Halt(EhciQh* qh, EhciQtd* qtd, u32 token)
{
	qtd->Token = EhciSwap32((token & ~EHCI_QTD_STS_ACTIVE) | EHCI_QTD_STS_HALT);
	qh->Overlay.Token = qtd->Token;
	SetStatus(EHCI_STS_ERR);
}

static EhciQh* GetActiveQh(void)
{
	if ((ReadRegOff(0x10) & EHCI_CMD_PSE) != 0)
	{
		const u32 first = EhciSwap32(((u32*)ReadRegOff(0x24))[0]);
		if ((first & EHCI_LINK_TERMINATE) == 0)
			return (EhciQh*)(first & ~0x1FU);
	}

	const u32 headAddr = ReadRegOff(0x28);
	if (headAddr == 0)
		return NULL;
	const u32 next = EhciSwap32(((EhciQh*)headAddr)->HorizontalLink) & ~0x1FU;
	return next == headAddr ? NULL : (EhciQh*)next;
}

// Runs the queue head on the periodic schedule or the asynchronous one
static void RunController(void)
{
	EhciQh* qh = GetActiveQh();
	if (qh == NULL)
		return;

	// Something else happens on the bus before the transfer is over
	if (MockPlugOther)
	{
		MockPlugOther = false;
		Plug(3, true);
		return;
	}
	if (MockUnplug)
	{
		MockUnplug = false;
		Unplug(0);
		return;
	}

	// The queue head from the last transfer must not be used again before the doorbell was answered
	if ((ReadRegOff(0x10) & EHCI_CMD_PSE) == 0)
	{
		CHECK(!MockQhInUse);
		MockQhInUse = true;
	}
	MockTransfers++;

	const u32 epChar = EhciSwap32(qh->EpChar);
	const u8 endpoint = (u8)((epChar >> 8) & 0x0FU);
	const u32 maxPacket = (epChar >> 16) & 0x7FFU;
	const bool useQtdToggle = (epChar & EHCI_QH_TOGGLE_FROM_QTD) != 0;
	MockDevice* device = FindDevice((u8)(epChar & 0x7FU));
	bool toggle = (EhciSwap32(qh->Overlay.Token) & EHCI_QTD_DT) != 0;
	u32 address = EhciSwap32(qh->Overlay.NextQtd);
	u8 setup[8] = { 0 };

	CHECK_EQUAL(useQtdToggle, endpoint == 0);
	while ((address & EHCI_LINK_TERMINATE) == 0)
	{
		EhciQtd* qtd = (EhciQtd*)address;
		const u32 token = EhciSwap32(qtd->Token);
		const u32 pid = token & (3U << 8);
		u32 length = (token >> 16) & 0x7FFFU;
		u8* data = (u8*)EhciSwap32(qtd->Buffer[0]);
		CHECK((token & EHCI_QTD_STS_ACTIVE) != 0);

		// All pages have to be in the descriptor
		for (u32 i = 1; length != 0 && ((u32)data & ~0xFFFU) + i * 0x1000U < (u32)data + length; i++)
		{
			CHECK(i < 5);
			if (i < 5)
				CHECK_EQUAL(EhciSwap32(qtd->Buffer[i]), ((u32)data & ~0xFFFU) + i * 0x1000U);
		}

		if (MockForceStall || (MockStallData && pid != EHCI_QTD_PID_SETUP))
		{
			Halt(qh, qtd, token);
			return;
		}
		if (MockNoAnswer || device == NULL)
		{
			Halt(qh, qtd, (token & ~EHCI_QTD_CERR(3)) | (1U << 3)); // Transaction error, no retries left
			return;
		}

		if (pid == EHCI_QTD_PID_SETUP)
		{
			CHECK_EQUAL(length, 8);
			CHECK((token & EHCI_QTD_DT) == 0);
			memcpy(setup, data, 8);
			length = 0;
		}
		else if (endpoint == 0)
		{
			CHECK((token & EHCI_QTD_DT) != 0);
			if (length != 0 && pid == EHCI_QTD_PID_IN)
				length -= AnswerRequest(setup, data, length);
			else
				length = 0;
		}
		else
		{
			toggle = MoveData(device, endpoint, pid == EHCI_QTD_PID_IN, maxPacket, toggle, data, &length);
		}

		qtd->Token = EhciSwap32((token & ~(EHCI_QTD_STS_ACTIVE | EHCI_QTD_DT | EHCI_QTD_BYTES(0x7FFF))) |
		                        EHCI_QTD_BYTES(length) | (toggle ? EHCI_QTD_DT : 0U) | (MockRetry ? 1U << 3 : 0U));
		qh->Overlay.Token = qtd->Token;
		address = EhciSwap32(qtd->NextQtd);
	}

	if (endpoint == 0 && setup[0] == 0 && setup[1] == USB_REQ_SET_ADDRESS)
	{
		device->Address = setup[2];
		device->ReadyTime = MockTime + 2000U;
	}
	else if (endpoint == 0 && setup[0] == 0 && setup[1] == USB_REQ_SET_CONFIGURATION)
	{
		device->Configuration = setup[2];
		device->TogglesIn = 0;
		device->TogglesOut = 0;
	}
	else if (endpoint == 0 && setup[0] == USB_RECIP_ENDPOINT && setup[1] == USB_REQ_CLEAR_FEATURE)
	{
		if (setup[4] & USB_ENDPOINT_DIR_MASK)
			device->TogglesIn &= (u16) ~(1U << (setup[4] & 0x0FU));
		else
			device->TogglesOut &= (u16) ~(1U << (setup[4] & 0x0FU));
	}
	SetStatus(EHCI_STS_INT);
}

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSCreateTimer(u32 delayUs, u32 periodUs, const s32 queueid, void* message UNUSED)
{
	CHECK_EQUAL(delayUs, 0);
	CHECK_EQUAL(periodUs, 0);
	CHECK_EQUAL(queueid, State.TimerQueueId);
	return 5;
}

s32 OSRestartTimer(s32 timerId, u32 timeUs, u32 repeatTimeUs UNUSED)
{
	CHECK_EQUAL(timerId, 5);
	CHECK(timeUs != 0);
	// The kernel ignores this while the timer is running
	if (!MockTimerRunning)
		MockTimerEnd = MockTime + timeUs;
	MockTimerRunning = true;
	return IPC_SUCCESS;
}

s32 OSStopTimer(s32 timerId UNUSED)
{
	MockTimerRunning = false;
	return IPC_SUCCESS;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, EHCI_DEVICE_PATH) == 0);
	return IPC_SUCCESS;
}

s32 OSRegisterEventHandler(u8 device, s32 queueid, void* message)
{
	CHECK_EQUAL(device, IRQ_EHCI);
	CHECK(message == EHCI_MSG_IRQ);
	MockInterruptQueue = queueid;
	return IPC_SUCCESS;
}

s32 OSClearAndEnableEvent(u32 event)
{
	CHECK_EQUAL(event, IRQ_EHCI);
	MockInterruptEnabled = true;
	RunController();
	return IPC_SUCCESS;
}

static bool IsInterruptActive(void)
{
	return (ReadRegOff(0x14) & ReadRegOff(0x18)) != 0 && (ReadRegOff(0xCC) & (1U << 15)) != 0;
}

// A module that waits for something that does not come never wakes up
s32 OSReceiveMessage(s32 queueid, void* message, MessageQueueFlags flags UNUSED)
{
	if (queueid == State.TimerQueueId)
	{
		CHECK(MockTimerRunning);
		AdvanceTime(MockTimerEnd - MockTime);
		*(void**)message = EHCI_MSG_TIMER;
		return IPC_SUCCESS;
	}

	const bool isWokenUp =
	    queueid == State.IrqQueueId && MockInterruptQueue == queueid && MockInterruptEnabled && IsInterruptActive();
	CHECK(isWokenUp);
	MockInterruptEnabled = false;
	*(void**)message = EHCI_MSG_IRQ;
	return isWokenUp ? IPC_SUCCESS : IPC_EINVAL;
}

s32 OSSendMessage(s32 queueid, void* message, MessageQueueFlags flags)
{
	CHECK_EQUAL(queueid, State.QueueId);
	CHECK(message == EHCI_MSG_IRQ);
	CHECK(flags != None); // The module would wait for itself when its queue is full
	MockSentMessages++;
	return IPC_SUCCESS;
}

s32 OSResourceReply(IpcMessage* message, s32 requestReturnValue)
{
	LastReplyMessage = message;
	LastReplyResult = requestReturnValue;
	ReplyCount++;
	return IPC_SUCCESS;
}

void OSDCFlushRange(const void* start UNUSED, u32 size UNUSED)
{
}

void OSDCInvalidateRange(const void* start UNUSED, u32 size UNUSED)
{
}

void OSAhbFlushFrom(AHBDEV type UNUSED)
{
}

void OSAhbFlushTo(AHBDEV type UNUSED)
{
}

u32 OSVirtualToPhysical(u32 virtualAddress)
{
	return virtualAddress;
}

// ---- Test helpers ----

static void* QueueBuf[16];
static void* IrqQueueBuf[8];

static void ResetEnv(void)
{
	memset(EhciMockRegs, 0, sizeof(EhciMockRegs));
	memset(EhciMockDmaPool, 0, sizeof(EhciMockDmaPool));
	memset(MockDevices, 0, sizeof(MockDevices));
	memset(MockBulkStore, 0, sizeof(MockBulkStore));
	MockBulkStoreLen = 0;
	MockTransfers = 0;
	MockLostPackets = 0;
	MockForceStall = false;
	MockStallData = false;
	MockNoAnswer = false;
	MockRetry = false;
	MockUnplug = false;
	MockPlugOther = false;
	MockTime = 0;
	MockTimerRunning = false;
	MockInterruptQueue = -1;
	MockInterruptEnabled = false;
	MockQhInUse = false;
	MockSentMessages = 0;
	LastReplyResult = 0;
	LastReplyMessage = NULL;
	ReplyCount = 0;
	NextQueueId = 0;

	// 4 ports in HCSPARAMS
	WriteRegOff(0x04, 0x00001004U);
	// Port 0: High-Speed USB 2.0 flash drive connected
	Plug(0, true);
	// Port 1: Low-Speed device (K-state) -> must be handed off to companion OHCI!
	WriteRegOff(0x58, EHCI_PORT_CCS | EHCI_PORT_LS_KSTATE);
	// Port 2: Full-Speed device (CCS=1, fails HS handshake) -> must also get PORT_OWNER!
	Plug(2, false);

	CHECK_EQUAL(EhciInit(&State, QueueBuf, 16, IrqQueueBuf, 8), IPC_SUCCESS);
}

// The interrupt arrives in the queue of the requests, as the kernel would do it
static void DeliverInterrupt(void)
{
	CHECK_EQUAL(MockInterruptQueue, State.QueueId);
	CHECK(MockInterruptEnabled && IsInterruptActive());
	MockInterruptEnabled = false;
	EhciProcessMessage(&State, EHCI_MSG_IRQ);
	CHECK(MockInterruptEnabled);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	u32 before = ReplyCount;
	EhciProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

static s32 SendIoctlv(s32 fd, u32 ioctl, u32 inCount, u32 ioCount, IoctlvMessageData* vecs)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = fd;
	msg.Request.Message.Ioctlv.Ioctl = ioctl;
	msg.Request.Message.Ioctlv.InputArgc = inCount;
	msg.Request.Message.Ioctlv.IoArgc = ioCount;
	msg.Request.Message.Ioctlv.MessageData = vecs;
	u32 before = ReplyCount;
	EhciProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

// ---- Test cases ----

static void TestInitCompanionHandoffAndEnum(void)
{
	ResetEnv();

	// Hollywood chicken bits, CONFIGFLAG=1, RUN|ASE set
	CHECK((ReadRegOff(0xCC) & EHCI_CHICKENBITS_INIT) == EHCI_CHICKENBITS_INIT);
	CHECK_EQUAL(ReadRegOff(0x50), 1U);
	CHECK_EQUAL(ReadRegOff(0x10), EHCI_CMD_RUN | EHCI_CMD_ASE | (1U << 16));
	CHECK((ReadRegOff(0xCC) & (1U << 15)) != 0); // Otherwise there are no interrupts

	// Port 0 enumerated High-Speed device (0781:5567, addr 1, config 3)
	CHECK((ReadRegOff(0x54) & EHCI_PORT_OWNER) == 0);
	CHECK((ReadRegOff(0x54) & EHCI_PORT_PE) != 0);
	CHECK_EQUAL(MockDevices[0].Address, 1U);
	CHECK_EQUAL(MockDevices[0].Configuration, 3U);
	CHECK(State.Devices[0].Connected);
	CHECK_EQUAL(State.Devices[0].VendorId, 0x0781U);
	CHECK_EQUAL(State.Devices[0].ProductId, 0x5567U);
	CHECK_EQUAL(State.Devices[0].InterfaceClass, USB_DEVICE_CLASS_MASS_STORAGE); // Comes from the interface

	// Port 1 (Low-Speed) and Port 2 (Full-Speed) handed off to companion OHCI
	CHECK((ReadRegOff(0x58) & EHCI_PORT_OWNER) != 0);
	CHECK((ReadRegOff(0x5C) & EHCI_PORT_OWNER) != 0);
}

static void TestRootHubAndDeviceList(void)
{
	ResetEnv();
	CHECK_EQUAL(SendOpen(EHCI_DEVICE_PATH), EHCI_ROOT_HUB_FD);
	CHECK_EQUAL(SendOpen("/dev/usb/ehc/0781/5567"), 0);
	CHECK_EQUAL(SendOpen("/dev/usb/ehc/1111/2222"), IPC_ENOENT);

	// GETHUBSTATUS ioctl
	u32 hubStatus = 0;
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTL;
	msg.Request.FileDescriptor = EHCI_ROOT_HUB_FD;
	msg.Request.Message.Ioctl.Ioctl = EHCI_IOCTL_GETHUBSTATUS;
	msg.Request.Message.Ioctl.IoBuffer = &hubStatus;
	msg.Request.Message.Ioctl.IoLength = sizeof(hubStatus);
	EhciProcessMessage(&State, &msg);
	CHECK_EQUAL(LastReplyResult, IPC_SUCCESS);
	CHECK_EQUAL(hubStatus & 0x0FU, 4U);

	// GETDEVLIST ioctlv
	u8 maxEntries = 4;
	u8 ifaceClass = USB_DEVICE_CLASS_MASS_STORAGE;
	u8 outCount = 0;
	EhciDeviceListEntry entries[4];
	memset(entries, 0, sizeof(entries));
	IoctlvMessageData vecs[4] = {
		{ &maxEntries, 1 },
		{ &ifaceClass, 1 },
		{ &outCount, 1 },
		{ entries, sizeof(entries) },
	};
	CHECK_EQUAL(SendIoctlv(EHCI_ROOT_HUB_FD, EHCI_IOCTL_GETDEVLIST, 2, 2, vecs), IPC_SUCCESS);
	CHECK_EQUAL(outCount, 1U);
	CHECK_EQUAL(entries[0].VendorId, 0x0781U);
	CHECK_EQUAL(entries[0].ProductId, 0x5567U);
	CHECK_EQUAL(entries[0].InterfaceClass, USB_DEVICE_CLASS_MASS_STORAGE);
}

static void TestControlBulkStallAndHotUnplug(void)
{
	ResetEnv();
	s32 fd = SendOpen("/dev/usb/ehc/0781/5567");
	CHECK_EQUAL(fd, 0);

	// Control IN transfer
	u8 reqType = USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_DEVICE;
	u8 req = 0x55;
	u16 val = EhciSwap16(0);
	u16 idx = EhciSwap16(0);
	u16 len = EhciSwap16(16);
	u8 ep0 = 0;
	u8 ctrlData[16] ALIGNED(32);
	memset(ctrlData, 0, sizeof(ctrlData));
	IoctlvMessageData ctrlVecs[7] = {
		{ &reqType, 1 }, { &req, 1 }, { &val, 2 }, { &idx, 2 }, { &len, 2 }, { &ep0, 1 }, { ctrlData, sizeof(ctrlData) },
	};
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_CTRLMSG, 6, 1, ctrlVecs), 8 + 16);
	CHECK_EQUAL(ctrlData[0], 0xA0);
	CHECK_EQUAL(ctrlData[15], 0xAF);

	// Bulk OUT then Bulk IN loopback
	u8 bulkEpOut = 0x02;
	u16 bulkLen = 32;
	u8 txBuf[32] ALIGNED(32);
	u8 rxBuf[32] ALIGNED(32);
	for (u32 i = 0; i < 32; i++)
		txBuf[i] = (u8)(0x30 + i);
	memset(rxBuf, 0, sizeof(rxBuf));

	IoctlvMessageData bulkOut[3] = { { &bulkEpOut, 1 }, { &bulkLen, 2 }, { txBuf, 32 } };
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_BLKMSG, 2, 1, bulkOut), 32);

	u8 bulkEpIn = 0x81;
	IoctlvMessageData bulkIn[3] = { { &bulkEpIn, 1 }, { &bulkLen, 2 }, { rxBuf, 32 } };
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_BLKMSG, 2, 1, bulkIn), 32);
	CHECK_BYTES(rxBuf, txBuf, 32);

	// Periodic Schedule Interrupt IN transfer (uses CMD_PSE + PeriodicListBase + IntrQh)
	u8 intrBuf[32] ALIGNED(32);
	memset(intrBuf, 0, sizeof(intrBuf));
	IoctlvMessageData intrIn[3] = { { &bulkEpIn, 1 }, { &bulkLen, 2 }, { intrBuf, 32 } };
	memcpy(MockBulkStore, txBuf, 32);
	MockBulkStoreLen = 32;
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_INTRMSG, 2, 1, intrIn), 32);
	CHECK_BYTES(intrBuf, txBuf, 32);
	CHECK((ReadRegOff(0x10) & EHCI_CMD_PSE) == 0); // PSE cleanly disabled after transfer

	// STALL handling
	MockForceStall = true;
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_BLKMSG, 2, 1, bulkIn), EHCI_ERR_STALL);
	MockForceStall = false;

	// A stall in the middle of a control transfer is one as well, no answer at all is something else
	MockStallData = true;
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_CTRLMSG, 6, 1, ctrlVecs), EHCI_ERR_STALL);
	MockStallData = false;
	MockNoAnswer = true;
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_CTRLMSG, 6, 1, ctrlVecs), EHCI_ERR_IO);
	MockNoAnswer = false;

	// A packet that needed a retry is not an error
	MockRetry = true;
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_CTRLMSG, 6, 1, ctrlVecs), 8 + 16);
	MockRetry = false;

	// Async DEVREMOVALHOOK fires when port 0 disconnects and EHCI_MSG_IRQ runs
	IpcMessage hookMsg;
	memset(&hookMsg, 0, sizeof(hookMsg));
	hookMsg.Request.Command = IOS_IOCTL;
	hookMsg.Request.FileDescriptor = fd;
	hookMsg.Request.Message.Ioctl.Ioctl = EHCI_IOCTL_DEVREMOVALHOOK;
	u32 beforeHook = ReplyCount;
	EhciProcessMessage(&State, &hookMsg);
	CHECK_EQUAL(ReplyCount, beforeHook); // Pending!

	// Simulate unplug on port 0
	Unplug(0);
	DeliverInterrupt();
	CHECK_EQUAL(ReplyCount, beforeHook + 1);
	CHECK(LastReplyMessage == &hookMsg);
	CHECK_EQUAL(LastReplyResult, IPC_SUCCESS);
	CHECK(!State.Devices[0].Connected);
}

static s32 Bulk(u8 endpoint, void* data, u32 length)
{
	return EhciBulkTransfer(&State, &State.Devices[0], endpoint, data, (u16)length);
}

// Both sides have to agree about the data toggle of every packet
static void TestDataToggles(void)
{
	static u8 out[1024] ALIGNED(32);
	static u8 in[1024] ALIGNED(32);

	ResetEnv();
	for (u32 i = 0; i < sizeof(out); i++)
		out[i] = (u8)(i * 3);

	// An odd number of packets changes the toggle, an even one does not. The endpoints do not share it
	for (u32 round = 0; round < 3; round++)
	{
		CHECK_EQUAL(Bulk(0x02, out, 31), 31);
		CHECK_EQUAL(Bulk(0x02, out + 31, 700), 700);
		CHECK_EQUAL(Bulk(0x81, in, 31), 31);
		CHECK_EQUAL(Bulk(0x81, in + 31, 700), 700);
		CHECK_BYTES(in, out, 731);
	}
	CHECK_EQUAL(MockLostPackets, 0);
	CHECK_EQUAL(MockDevices[0].TogglesOut, 1U << 2);
	CHECK_EQUAL(MockDevices[0].TogglesIn, 1U << 1);

	// The interrupt endpoints count in the same way
	MockBulkStoreLen = 8;
	CHECK_EQUAL(EhciInterruptTransfer(&State, &State.Devices[0], 0x83, in, 8), 8);
	MockBulkStoreLen = 8;
	CHECK_EQUAL(EhciInterruptTransfer(&State, &State.Devices[0], 0x83, in, 8), 8);
	CHECK_EQUAL(MockLostPackets, 0);

	// After a stall the client clears it, then this endpoint starts again
	const u8 clearHalt[8] = { USB_RECIP_ENDPOINT, USB_REQ_CLEAR_FEATURE, USB_ENDPOINT_HALT, 0, 0x81, 0, 0, 0 };
	CHECK_EQUAL(EhciControlTransfer(&State, &State.Devices[0], clearHalt, NULL, 0), 8);
	CHECK_EQUAL(MockDevices[0].TogglesIn, 0);
	CHECK_EQUAL(Bulk(0x02, out, 100), 100);
	CHECK_EQUAL(Bulk(0x81, in, 100), 100);
	CHECK_BYTES(in, out, 100);
	CHECK_EQUAL(MockLostPackets, 0);

	// A new configuration starts all of them again
	const u8 setConfiguration[8] = { 0, USB_REQ_SET_CONFIGURATION, 1, 0, 0, 0, 0, 0 };
	CHECK_EQUAL(EhciControlTransfer(&State, &State.Devices[0], setConfiguration, NULL, 0), 8);
	CHECK_EQUAL(Bulk(0x02, out, 100), 100);
	CHECK_EQUAL(Bulk(0x81, in, 100), 100);
	CHECK_EQUAL(MockLostPackets, 0);
}

// More data than one descriptor can describe
static void TestLongTransfers(void)
{
	static u8 out[0x9000 + 32] ALIGNED(4096);
	static u8 in[0x9000 + 32] ALIGNED(4096);

	ResetEnv();
	for (u32 i = 0; i < sizeof(out); i++)
		out[i] = (u8)(i ^ (i >> 8));

	const u32 before = MockTransfers;
	CHECK_EQUAL(Bulk(0x02, out + 32, 0x9000), 0x9000);
	CHECK_EQUAL(MockTransfers, before + 3);
	CHECK_EQUAL(Bulk(0x81, in + 32, 0x9000), 0x9000);
	CHECK_BYTES(in + 32, out + 32, 0x9000);

	// The device has less data than requested
	CHECK_EQUAL(Bulk(0x02, out, 0x4000 + 100), 0x4000 + 100);
	CHECK_EQUAL(Bulk(0x81, in, 0x9000), 0x4000 + 100);
	CHECK_EQUAL(MockLostPackets, 0);

	const u8 setup[8] = { USB_DIR_IN | USB_TYPE_VENDOR, 1, 0, 0, 0, 0, 1, 0x40 };
	CHECK_EQUAL(EhciControlTransfer(&State, &State.Devices[0], setup, in, 0x4001), IPC_EINVAL);
	CHECK_EQUAL(Bulk(0x81, NULL, 16), IPC_EINVAL);
}

static void TestHotPlug(void)
{
	u8 data[32] ALIGNED(32) = { 0 };

	ResetEnv();
	CHECK_EQUAL(MockInterruptQueue, State.QueueId);
	CHECK(MockInterruptEnabled);

	// A device that is plugged in later
	Plug(3, true);
	DeliverInterrupt();
	CHECK(State.Devices[1].Connected);
	CHECK_EQUAL(State.Devices[1].Port, 3);
	CHECK_EQUAL(MockDevices[3].Address, 2);
	CHECK_EQUAL(MockDevices[3].Configuration, 3);

	// The first contact is lost again right away
	Unplug(3);
	DeliverInterrupt();
	CHECK(!State.Devices[1].Connected);

	// It was unplugged and plugged in again before anybody looked: that is a new device
	IpcMessage hook;
	memset(&hook, 0, sizeof(hook));
	hook.Request.Command = IOS_IOCTL;
	hook.Request.Message.Ioctl.Ioctl = EHCI_IOCTL_DEVREMOVALHOOK;
	EhciProcessMessage(&State, &hook);
	Plug(0, true);
	DeliverInterrupt();
	CHECK(LastReplyMessage == &hook);
	CHECK(State.Devices[0].Connected);
	CHECK_EQUAL(MockDevices[0].Address, 3);
	CHECK_EQUAL(Bulk(0x02, data, 32), 32);

	// Another device appears during a transfer. The transfer goes on, the device is added afterwards
	MockPlugOther = true;
	IpcMessage message;
	u8 endpoint = 0x02;
	u16 length = 32;
	IoctlvMessageData vectors[3] = { { &endpoint, 1 }, { &length, 2 }, { data, 32 } };
	memset(&message, 0, sizeof(message));
	message.Request.Command = IOS_IOCTLV;
	message.Request.Message.Ioctlv.Ioctl = EHCI_IOCTL_BLKMSG;
	message.Request.Message.Ioctlv.InputArgc = 2;
	message.Request.Message.Ioctlv.IoArgc = 1;
	message.Request.Message.Ioctlv.MessageData = vectors;
	EhciProcessMessage(&State, &message);
	CHECK_EQUAL(LastReplyResult, 32);
	CHECK(State.Devices[1].Connected);
	CHECK_EQUAL(MockInterruptQueue, State.QueueId);

	// The device goes away during its own transfer. There is no reason to wait for the controller to give up
	const u32 transfersBefore = MockTransfers;
	MockUnplug = true;
	EhciProcessMessage(&State, &message);
	CHECK_EQUAL(LastReplyResult, EHCI_ERR_IO);
	CHECK_EQUAL(MockTransfers, transfersBefore);
	CHECK(!State.Devices[0].Connected);
	CHECK(State.Devices[1].Connected);

	// Something that changes during a scan is not forgotten
	const u32 sentBefore = MockSentMessages;
	MockUnplug = true;
	Plug(0, true);
	DeliverInterrupt();
	CHECK(!State.Devices[0].Connected);
	CHECK_EQUAL(MockSentMessages, sentBefore + 1);
	EhciProcessMessage(&State, EHCI_MSG_IRQ);
	CHECK_EQUAL(MockSentMessages, sentBefore + 1);
}

static void TestSuspendAndResume(void)
{
	ResetEnv();

	// A port that is not suspended stays as it is
	const u32 before = MockTime;
	CHECK_EQUAL(EhciResumePort(&State, 0), IPC_SUCCESS);
	CHECK_EQUAL(MockTime, before);

	CHECK_EQUAL(EhciSuspendPort(&State, 0), IPC_SUCCESS);
	CHECK((ReadRegOff(0x54) & EHCI_PORT_SUSPEND) != 0);
	CHECK_EQUAL(EhciResumePort(&State, 0), IPC_SUCCESS);
	CHECK(MockTime - before >= 30000U);
	CHECK((ReadRegOff(0x54) & EHCI_PORT_RESUME) == 0);
	CHECK((ReadRegOff(0x54) & EHCI_PORT_PE) != 0);
	CHECK_EQUAL(EhciResumePort(&State, 4), IPC_EINVAL);
}

int main(void)
{
	TestInitCompanionHandoffAndEnum();
	TestRootHubAndDeviceList();
	TestControlBulkStallAndHotUnplug();
	TestDataToggles();
	TestLongTransfers();
	TestHotPlug();
	TestSuspendAndResume();
	return TestFinish("ehci");
}
