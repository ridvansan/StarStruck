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

// ---- Mock EHCI 1.0 controller & USB 2.0 High-Speed device ----

static bool MockPortIsHighSpeed[EHCI_MAX_PORTS];
static u8 MockDevAddress;
static u8 MockDevConfig;
static u8 MockBulkStore[0x100];
static u32 MockBulkStoreLen;
static bool MockForceStall;

static s32 LastReplyResult;
static IpcMessage* LastReplyMessage;
static u32 ReplyCount;
static s32 NextQueueId;

static u32 ReadRegOff(u32 off)
{
	return EhciMockRegs[off / sizeof(u32)];
}

static void WriteRegOff(u32 off, u32 val)
{
	EhciMockRegs[off / sizeof(u32)] = val;
}

void EhciMockWrite32(u32 reg, u32 val)
{
	u32 off = reg - EHCI_HW_BASE;

	// USBCMD: self-clearing HCRESET
	if (off == 0x10)
	{
		if (val & EHCI_CMD_RESET)
			val &= ~EHCI_CMD_RESET;
		WriteRegOff(off, val);
		return;
	}

	// USBSTS: W1C on status interrupt bits [5:0]
	if (off == 0x14)
	{
		u32 cur = ReadRegOff(off);
		WriteRegOff(off, cur & ~(val & 0x3FU));
		return;
	}

	// PORTSC[0..3]: W1C on CSC/PEC/OCC, and clearing RESET enables port if High-Speed device attached
	if (off >= 0x54 && off < 0x54 + EHCI_MAX_PORTS * 4U)
	{
		u32 port = (off - 0x54) / 4U;
		u32 cur = ReadRegOff(off);
		bool wasReset = (cur & EHCI_PORT_RESET) != 0;
		bool nowReset = (val & EHCI_PORT_RESET) != 0;

		u32 next = (cur & (EHCI_PORT_CCS | EHCI_PORT_LS_MASK)) | (val & ~(EHCI_PORT_CCS | EHCI_PORT_LS_MASK | EHCI_PORT_W1C_BITS));
		next |= (cur & EHCI_PORT_W1C_BITS) & ~(val & EHCI_PORT_W1C_BITS);

		if (wasReset && !nowReset && (cur & EHCI_PORT_CCS) && MockPortIsHighSpeed[port])
			next |= EHCI_PORT_PE;

		WriteRegOff(off, next);
		return;
	}

	WriteRegOff(off, val);
}

// Execute any active QH on either the Periodic Schedule (when CMD_PSE is set) or the Async Schedule
static void SimulateEhciAsyncSchedule(void)
{
	EhciQh* work = NULL;
	if ((ReadRegOff(0x10) & EHCI_CMD_PSE) != 0)
	{
		u32* periodic = (u32*)ReadRegOff(0x24);
		if (periodic != NULL)
		{
			u32 first = EhciSwap32(periodic[0]);
			if ((first & EHCI_LINK_TERMINATE) == 0)
				work = (EhciQh*)(first & ~0x1FU);
		}
	}
	if (work == NULL)
	{
		u32 headAddr = ReadRegOff(0x28);
		if (headAddr == 0)
			return;
		EhciQh* head = (EhciQh*)headAddr;
		u32 nextLink = EhciSwap32(head->HorizontalLink) & ~0x1FU;
		if (nextLink == headAddr || nextLink == 0)
			return;
		work = (EhciQh*)nextLink;
	}
	u32 epChar = EhciSwap32(work->EpChar);
	u8 epNum = (u8)((epChar >> 8) & 0x0FU);
	u32 qtdAddr = EhciSwap32(work->Overlay.NextQtd);

	u8 lastSetup[8] = { 0 };
	bool hasSetup = false;

	while ((qtdAddr & EHCI_LINK_TERMINATE) == 0 && qtdAddr != 0)
	{
		EhciQtd* qtd = (EhciQtd*)qtdAddr;
		u32 tok = EhciSwap32(qtd->Token);
		if ((tok & EHCI_QTD_STS_ACTIVE) == 0)
			break;

		if (MockForceStall)
		{
			tok = (tok & ~EHCI_QTD_STS_ACTIVE) | EHCI_QTD_STS_HALT;
			qtd->Token = EhciSwap32(tok);
			WriteRegOff(0x14, ReadRegOff(0x14) | EHCI_STS_ERR);
			return;
		}

		u32 pid = tok & (3U << 8);
		u32 len = (tok >> 16) & 0x7FFFU;
		u8* buf = (u8*)EhciSwap32(qtd->Buffer[0]);

		if (pid == EHCI_QTD_PID_SETUP && buf != NULL && len == 8)
		{
			memcpy(lastSetup, buf, 8);
			hasSetup = true;
			if (lastSetup[1] == USB_REQ_SET_ADDRESS)
				MockDevAddress = lastSetup[2];
			else if (lastSetup[1] == USB_REQ_SET_CONFIGURATION)
				MockDevConfig = lastSetup[2];
		}
		else if (epNum == 0 && hasSetup && pid == EHCI_QTD_PID_IN && buf != NULL && len > 0)
		{
			if (lastSetup[1] == USB_REQ_GET_DESCRIPTOR && lastSetup[3] == USB_DT_DEVICE)
			{
				UsbDeviceDescriptor desc;
				memset(&desc, 0, sizeof(desc));
				desc.Length = sizeof(desc);
				desc.DescriptorType = USB_DT_DEVICE;
				desc.USB = EhciSwap16(0x0200);
				desc.DeviceClass = USB_DEVICE_CLASS_MASS_STORAGE;
				desc.MaxPacketSize0 = 64;
				desc.VendorId = EhciSwap16(0x0781); // SanDisk
				desc.ProductId = EhciSwap16(0x5567);
				desc.NumberOfConfigurations = 1;
				u32 copyLen = len < sizeof(desc) ? len : sizeof(desc);
				memcpy(buf, &desc, copyLen);
			}
			else
			{
				for (u32 i = 0; i < len; i++)
					buf[i] = (u8)(0xA0 + i);
			}
		}
		else if (epNum != 0 && pid == EHCI_QTD_PID_OUT && buf != NULL)
		{
			u32 copyLen = len < sizeof(MockBulkStore) ? len : sizeof(MockBulkStore);
			memcpy(MockBulkStore, buf, copyLen);
			MockBulkStoreLen = copyLen;
		}
		else if (epNum != 0 && pid == EHCI_QTD_PID_IN && buf != NULL)
		{
			u32 copyLen = len < MockBulkStoreLen ? len : MockBulkStoreLen;
			memcpy(buf, MockBulkStore, copyLen);
			len -= copyLen;
			tok = (tok & ~(0x7FFFU << 16)) | EHCI_QTD_BYTES(len);
			tok &= ~EHCI_QTD_STS_ACTIVE;
			qtd->Token = EhciSwap32(tok);
			qtdAddr = EhciSwap32(qtd->NextQtd);
			continue;
		}

		// Mark qTD completed (ACTIVE=0, TotalBytes=0)
		tok &= ~(EHCI_QTD_STS_ACTIVE | (0x7FFFU << 16));
		qtd->Token = EhciSwap32(tok);
		qtdAddr = EhciSwap32(qtd->NextQtd);
	}

	WriteRegOff(0x14, ReadRegOff(0x14) | EHCI_STS_INT);
}

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, EHCI_DEVICE_PATH) == 0);
	return IPC_SUCCESS;
}

s32 OSRegisterEventHandler(u8 device, s32 queueid UNUSED, void* message UNUSED)
{
	CHECK_EQUAL(device, IRQ_EHCI);
	return IPC_SUCCESS;
}

s32 OSClearAndEnableEvent(u32 event)
{
	CHECK_EQUAL(event, IRQ_EHCI);
	SimulateEhciAsyncSchedule();
	return IPC_SUCCESS;
}

s32 OSReceiveMessage(s32 queueid UNUSED, void* message, MessageQueueFlags flags UNUSED)
{
	SimulateEhciAsyncSchedule();
	if (message != NULL)
		*(void**)message = EHCI_MSG_IRQ;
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

static EhciState State;
static void* QueueBuf[16];
static void* IrqQueueBuf[8];

static void ResetEnv(void)
{
	memset(EhciMockRegs, 0, sizeof(EhciMockRegs));
	memset(EhciMockDmaPool, 0, sizeof(EhciMockDmaPool));
	memset(MockPortIsHighSpeed, 0, sizeof(MockPortIsHighSpeed));
	memset(MockBulkStore, 0, sizeof(MockBulkStore));
	MockBulkStoreLen = 0;
	MockDevAddress = 0;
	MockDevConfig = 0;
	MockForceStall = false;
	LastReplyResult = 0;
	LastReplyMessage = NULL;
	ReplyCount = 0;
	NextQueueId = 0;

	// 4 ports in HCSPARAMS
	WriteRegOff(0x04, 0x00001004U);
	// Port 0: High-Speed USB 2.0 flash drive connected
	WriteRegOff(0x54, EHCI_PORT_CCS | EHCI_PORT_CSC);
	MockPortIsHighSpeed[0] = true;
	// Port 1: Low-Speed device (K-state) -> must be handed off to companion OHCI!
	WriteRegOff(0x58, EHCI_PORT_CCS | EHCI_PORT_LS_KSTATE);
	// Port 2: Full-Speed device (CCS=1, fails HS handshake) -> must also get PORT_OWNER!
	WriteRegOff(0x5C, EHCI_PORT_CCS);
	MockPortIsHighSpeed[2] = false;

	CHECK_EQUAL(EhciInit(&State, QueueBuf, 16, IrqQueueBuf, 8), IPC_SUCCESS);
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
	CHECK_EQUAL(ReadRegOff(0x10), EHCI_CMD_RUN | EHCI_CMD_ASE);

	// Port 0 enumerated High-Speed device (0781:5567, addr 1, config 1)
	CHECK((ReadRegOff(0x54) & EHCI_PORT_OWNER) == 0);
	CHECK((ReadRegOff(0x54) & EHCI_PORT_PE) != 0);
	CHECK_EQUAL(MockDevAddress, 1U);
	CHECK_EQUAL(MockDevConfig, 1U);
	CHECK(State.Devices[0].Connected);
	CHECK_EQUAL(State.Devices[0].VendorId, 0x0781U);
	CHECK_EQUAL(State.Devices[0].ProductId, 0x5567U);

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
	u8 ifaceClass = 0;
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
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_INTRMSG, 2, 1, intrIn), 32);
	CHECK_BYTES(intrBuf, txBuf, 32);
	CHECK((ReadRegOff(0x10) & EHCI_CMD_PSE) == 0); // PSE cleanly disabled after transfer

	// STALL handling
	MockForceStall = true;
	CHECK_EQUAL(SendIoctlv(fd, EHCI_IOCTL_BLKMSG, 2, 1, bulkIn), EHCI_ERR_STALL);
	MockForceStall = false;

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
	WriteRegOff(0x54, EHCI_PORT_CSC | EHCI_PORT_POWER);
	EhciProcessMessage(&State, EHCI_MSG_IRQ);
	CHECK_EQUAL(ReplyCount, beforeHook + 1);
	CHECK(LastReplyMessage == &hookMsg);
	CHECK_EQUAL(LastReplyResult, IPC_SUCCESS);
	CHECK(!State.Devices[0].Connected);
}

int main(void)
{
	TestInitCompanionHandoffAndEnum();
	TestRootHubAndDeviceList();
	TestControlBulkStallAndHotUnplug();
	return TestFinish("ehci");
}
