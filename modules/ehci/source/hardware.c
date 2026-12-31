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

static void FillQtdBuffers(EhciQtd* qtd, void* data, u32 length)
{
	for (u32 i = 0; i < 5; i++)
		qtd->Buffer[i] = 0;

	if (data == NULL || length == 0)
		return;

	u32 addr = OSVirtualToPhysical((u32)data);
	qtd->Buffer[0] = EhciSwap32(addr);

	u32 page = (addr & ~0xFFFU) + 0x1000U;
	for (u32 i = 1; i < 5 && page < addr + length; i++, page += 0x1000U)
		qtd->Buffer[i] = EhciSwap32(page);
}

static s32 ExecuteQhTransfer(EhciState* state, u8 devAddr, u8 endpoint, u16 maxPacket, bool isControl,
                             EhciQtd* firstQtd, EhciQtd* lastQtd)
{
	EhciQh* head = state->AsyncHeadQh;
	EhciQh* work = state->WorkQh;

	u32 headPhys = OSVirtualToPhysical((u32)head);
	u32 workPhys = OSVirtualToPhysical((u32)work);
	u32 firstPhys = OSVirtualToPhysical((u32)firstQtd);

	memset(work, 0, sizeof(*work));
	work->HorizontalLink = EhciSwap32(headPhys | EHCI_LINK_TYPE_QH);

	// High-speed endpoint (EPS = 2 << 12), DTC=1 for control transfers so qTD toggle bits control DATA0/DATA1
	u32 epChar = ((u32)devAddr & 0x7FU) | (((u32)(endpoint & 0x0FU)) << 8) | (2U << 12) |
	             (((u32)(maxPacket & 0x7FFU)) << 16);
	if (isControl)
		epChar |= (1U << 14); // DTC (Data Toggle Control)

	work->EpChar = EhciSwap32(epChar);
	work->EpCap = EhciSwap32(1U << 30); // Mult = 1 transaction per microframe
	work->Overlay.NextQtd = EhciSwap32(firstPhys);
	work->Overlay.AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);

	// Clear pending transfer status bits and link work QH into async ring
	EhciRegWrite(EHCI_REG_USBSTS, EHCI_STS_INT | EHCI_STS_ERR);
	head->HorizontalLink = EhciSwap32(workPhys | EHCI_LINK_TYPE_QH);
	OSAhbFlushFrom(AHB_STARLET);
	OSAhbFlushTo(AHB_EHCI);

	// Wait for EHCI interrupt completing the transfer
	OSClearAndEnableEvent(IRQ_EHCI);
	void* msg = NULL;
	s32 waitRet = OSReceiveMessage(state->IrqQueueId, &msg, 0);

	// Unlink work QH from async ring
	head->HorizontalLink = EhciSwap32(headPhys | EHCI_LINK_TYPE_QH);
	OSAhbFlushFrom(AHB_EHCI);
	OSAhbFlushTo(AHB_STARLET);

	u32 sts = EhciRegRead(EHCI_REG_USBSTS);
	EhciRegWrite(EHCI_REG_USBSTS, sts & (EHCI_STS_INT | EHCI_STS_ERR | EHCI_STS_HSE | EHCI_STS_IAA));

	if (waitRet != IPC_SUCCESS)
		return EHCI_ERR_IO;

	// Walk all linked qTDs up to lastQtd to check errors
	u32 token = EhciSwap32(lastQtd->Token);
	if (token & EHCI_QTD_STS_HALT)
		return EHCI_ERR_STALL;
	if (token & (EHCI_QTD_STS_ACTIVE | EHCI_QTD_STS_ERR))
		return EHCI_ERR_IO;

	return IPC_SUCCESS;
}

s32 EhciControlTransfer(EhciState* state, u8 devAddr, u8 maxPacket, const u8 setup[8], void* data, u16 length)
{
	EhciQtd* qtdSetup = &state->QtdPool[0];
	EhciQtd* qtdData = &state->QtdPool[1];
	EhciQtd* qtdStatus = &state->QtdPool[2];

	memcpy(state->SetupBuffer, setup, 8);
	OSDCFlushRange(state->SetupBuffer, 8);

	bool isIn = (setup[0] & USB_DIR_IN) != 0;
	if (data != NULL && length > 0)
	{
		if (isIn)
			OSDCInvalidateRange(data, length);
		else
			OSDCFlushRange(data, length);
	}

	u32 dataPhys = OSVirtualToPhysical((u32)qtdData);
	u32 statusPhys = OSVirtualToPhysical((u32)qtdStatus);

	// SETUP qTD (DATA0, 8 bytes)
	memset(qtdSetup, 0, sizeof(*qtdSetup));
	qtdSetup->NextQtd = EhciSwap32((length > 0 && data != NULL) ? dataPhys : statusPhys);
	qtdSetup->AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	qtdSetup->Token = EhciSwap32(EHCI_QTD_STS_ACTIVE | EHCI_QTD_PID_SETUP | EHCI_QTD_CERR(3) | EHCI_QTD_BYTES(8));
	FillQtdBuffers(qtdSetup, state->SetupBuffer, 8);

	// Optional DATA qTD (DATA1)
	if (length > 0 && data != NULL)
	{
		memset(qtdData, 0, sizeof(*qtdData));
		qtdData->NextQtd = EhciSwap32(statusPhys);
		qtdData->AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
		qtdData->Token = EhciSwap32(EHCI_QTD_DT | EHCI_QTD_STS_ACTIVE |
		                            (isIn ? EHCI_QTD_PID_IN : EHCI_QTD_PID_OUT) | EHCI_QTD_CERR(3) |
		                            EHCI_QTD_BYTES(length));
		FillQtdBuffers(qtdData, data, length);
	}

	// STATUS qTD (DATA1, opposite direction, 0 bytes, IOC)
	memset(qtdStatus, 0, sizeof(*qtdStatus));
	qtdStatus->NextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	qtdStatus->AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	qtdStatus->Token = EhciSwap32(EHCI_QTD_DT | EHCI_QTD_IOC | EHCI_QTD_STS_ACTIVE |
	                              ((length > 0 && isIn) ? EHCI_QTD_PID_OUT : EHCI_QTD_PID_IN) | EHCI_QTD_CERR(3));

	s32 res = ExecuteQhTransfer(state, devAddr, 0, maxPacket == 0 ? 64 : maxPacket, true, qtdSetup, qtdStatus);
	if (res < 0)
		return res;

	// Check setup & data qTD errors as well
	if (EhciSwap32(qtdSetup->Token) & EHCI_QTD_STS_HALT)
		return EHCI_ERR_STALL;

	u32 transferred = 8; // USBv0 control transfer return includes the 8-byte setup packet
	if (length > 0 && data != NULL)
	{
		u32 dataTok = EhciSwap32(qtdData->Token);
		if (dataTok & EHCI_QTD_STS_HALT)
			return EHCI_ERR_STALL;
		u32 remaining = (dataTok >> 16) & 0x7FFFU;
		u32 actual = remaining <= length ? (u32)length - remaining : 0U;
		if (isIn)
			OSDCInvalidateRange(data, length);
		transferred += actual;
	}

	return (s32)transferred;
}

s32 EhciBulkTransfer(EhciState* state, u8 devAddr, u8 endpoint, u16 maxPacket, void* data, u16 length)
{
	EhciQtd* qtd = &state->QtdPool[0];
	bool isIn = (endpoint & USB_ENDPOINT_DIR_MASK) != 0;

	if (data != NULL && length > 0)
	{
		if (isIn)
			OSDCInvalidateRange(data, length);
		else
			OSDCFlushRange(data, length);
	}

	memset(qtd, 0, sizeof(*qtd));
	qtd->NextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	qtd->AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	qtd->Token = EhciSwap32(EHCI_QTD_IOC | EHCI_QTD_STS_ACTIVE | (isIn ? EHCI_QTD_PID_IN : EHCI_QTD_PID_OUT) |
	                        EHCI_QTD_CERR(3) | EHCI_QTD_BYTES(length));
	FillQtdBuffers(qtd, data, length);

	s32 res = ExecuteQhTransfer(state, devAddr, endpoint & USB_ENDPOINT_NUMBER_MASK, maxPacket == 0 ? 512 : maxPacket,
	                            false, qtd, qtd);
	if (res < 0)
		return res;

	u32 remaining = (EhciSwap32(qtd->Token) >> 16) & 0x7FFFU;
	u32 actual = remaining <= length ? (u32)length - remaining : 0U;
	if (isIn && data != NULL && length > 0)
		OSDCInvalidateRange(data, length);

	return (s32)actual;
}

s32 EhciInterruptTransfer(EhciState* state, u8 devAddr, u8 endpoint, u16 maxPacket, void* data, u16 length)
{
	EhciQh* intrQh = state->IntrQh;
	EhciQtd* qtd = &state->QtdPool[0];
	bool isIn = (endpoint & USB_ENDPOINT_DIR_MASK) != 0;

	if (data != NULL && length > 0)
	{
		if (isIn)
			OSDCInvalidateRange(data, length);
		else
			OSDCFlushRange(data, length);
	}

	u32 qtdPhys = OSVirtualToPhysical((u32)qtd);
	u32 qhPhys = OSVirtualToPhysical((u32)intrQh);

	memset(qtd, 0, sizeof(*qtd));
	qtd->NextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	qtd->AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);
	qtd->Token = EhciSwap32(EHCI_QTD_IOC | EHCI_QTD_STS_ACTIVE | (isIn ? EHCI_QTD_PID_IN : EHCI_QTD_PID_OUT) |
	                        EHCI_QTD_CERR(3) | EHCI_QTD_BYTES(length));
	FillQtdBuffers(qtd, data, length);

	memset(intrQh, 0, sizeof(*intrQh));
	intrQh->HorizontalLink = EhciSwap32(EHCI_LINK_TERMINATE);
	u32 epChar = ((u32)devAddr & 0x7FU) | (((u32)(endpoint & 0x0FU)) << 8) | (2U << 12) |
	             (((u32)((maxPacket == 0 ? 64 : maxPacket) & 0x7FFU)) << 16);
	intrQh->EpChar = EhciSwap32(epChar);
	// S-mask = 0x01 (microframe 0 interrupt polling), Mult = 1
	intrQh->EpCap = EhciSwap32((1U << 30) | 0x01U);
	intrQh->Overlay.NextQtd = EhciSwap32(qtdPhys);
	intrQh->Overlay.AltNextQtd = EhciSwap32(EHCI_LINK_TERMINATE);

	// Link IntrQh into Periodic Frame List (every 8 frames) & enable Periodic Schedule (CMD_PSE)
	u32* periodic = (u32*)EHCI_PERIODIC_BASE;
	for (u32 i = 0; i < 1024; i += 8)
		periodic[i] = EhciSwap32(qhPhys | EHCI_LINK_TYPE_QH);

	EhciRegWrite(EHCI_REG_USBSTS, EHCI_STS_INT | EHCI_STS_ERR);
	OSAhbFlushFrom(AHB_STARLET);
	OSAhbFlushTo(AHB_EHCI);
	EhciRegWrite(EHCI_REG_USBCMD, EhciRegRead(EHCI_REG_USBCMD) | EHCI_CMD_PSE);

	OSClearAndEnableEvent(IRQ_EHCI);
	void* msg = NULL;
	s32 waitRet = OSReceiveMessage(state->IrqQueueId, &msg, 0);

	// Disable Periodic Schedule and unlink IntrQh
	EhciRegWrite(EHCI_REG_USBCMD, EhciRegRead(EHCI_REG_USBCMD) & ~EHCI_CMD_PSE);
	for (u32 i = 0; i < 1024; i += 8)
		periodic[i] = EhciSwap32(EHCI_LINK_TERMINATE);
	OSAhbFlushFrom(AHB_EHCI);
	OSAhbFlushTo(AHB_STARLET);

	u32 sts = EhciRegRead(EHCI_REG_USBSTS);
	EhciRegWrite(EHCI_REG_USBSTS, sts & (EHCI_STS_INT | EHCI_STS_ERR));

	if (waitRet != IPC_SUCCESS)
		return EHCI_ERR_IO;

	u32 tok = EhciSwap32(qtd->Token);
	if (tok & EHCI_QTD_STS_HALT)
		return EHCI_ERR_STALL;
	if (tok & (EHCI_QTD_STS_ACTIVE | EHCI_QTD_STS_ERR))
		return EHCI_ERR_IO;

	u32 remaining = (tok >> 16) & 0x7FFFU;
	u32 actual = remaining <= length ? (u32)length - remaining : 0U;
	if (isIn && data != NULL && length > 0)
		OSDCInvalidateRange(data, length);

	return (s32)actual;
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

static void EnumeratePort(EhciState* state, u8 port)
{
	u32 portsc = EhciRegRead(EHCI_REG_PORTSC(port));
	if ((portsc & EHCI_PORT_CCS) == 0)
		return;

	// If line status shows Low-Speed K-state, hand off immediately to companion OHCI controller
	if ((portsc & EHCI_PORT_LS_MASK) == EHCI_PORT_LS_KSTATE)
	{
		EhciRegWrite(EHCI_REG_PORTSC(port), (portsc & ~EHCI_PORT_W1C_BITS) | EHCI_PORT_OWNER);
		return;
	}

	// Assert port reset (clearing PE as required by EHCI 1.0 spec), then release
	EhciRegWrite(EHCI_REG_PORTSC(port), ((portsc & ~(EHCI_PORT_PE | EHCI_PORT_W1C_BITS)) | EHCI_PORT_RESET));
	portsc = EhciRegRead(EHCI_REG_PORTSC(port));
	EhciRegWrite(EHCI_REG_PORTSC(port), portsc & ~(EHCI_PORT_RESET | EHCI_PORT_W1C_BITS));

	portsc = EhciRegRead(EHCI_REG_PORTSC(port));
	if ((portsc & EHCI_PORT_PE) == 0)
	{
		// Device did not negotiate High-Speed -> release port to companion OHCI controller
		EhciRegWrite(EHCI_REG_PORTSC(port), (portsc & ~EHCI_PORT_W1C_BITS) | EHCI_PORT_OWNER);
		return;
	}

	EhciDevice* dev = FindFreeDeviceSlot(state);
	if (dev == NULL)
		return;

	u8 addr = ++state->NextAddress;
	if (addr == 0 || addr > 127)
		addr = state->NextAddress = 1;

	// 1. SET_ADDRESS(addr) to default address 0
	u8 setup[8];
	setup[0] = USB_DIR_OUT | USB_TYPE_STANDARD | USB_RECIP_DEVICE;
	setup[1] = USB_REQ_SET_ADDRESS;
	setup[2] = addr;
	setup[3] = 0;
	setup[4] = 0;
	setup[5] = 0;
	setup[6] = 0;
	setup[7] = 0;
	if (EhciControlTransfer(state, 0, 64, setup, NULL, 0) < 0)
		return;

	// 2. GET_DESCRIPTOR(DEVICE, 18 bytes)
	UsbDeviceDescriptor desc ALIGNED(32);
	memset(&desc, 0, sizeof(desc));
	setup[0] = USB_DIR_IN | USB_TYPE_STANDARD | USB_RECIP_DEVICE;
	setup[1] = USB_REQ_GET_DESCRIPTOR;
	setup[2] = 0;
	setup[3] = USB_DT_DEVICE;
	setup[4] = 0;
	setup[5] = 0;
	setup[6] = sizeof(desc);
	setup[7] = 0;
	if (EhciControlTransfer(state, addr, 64, setup, &desc, sizeof(desc)) < (s32)(8 + sizeof(desc)))
		return;

	// 3. SET_CONFIGURATION(1)
	setup[0] = USB_DIR_OUT | USB_TYPE_STANDARD | USB_RECIP_DEVICE;
	setup[1] = USB_REQ_SET_CONFIGURATION;
	setup[2] = 1;
	setup[3] = 0;
	setup[4] = 0;
	setup[5] = 0;
	setup[6] = 0;
	setup[7] = 0;
	if (EhciControlTransfer(state, addr, desc.MaxPacketSize0 ? desc.MaxPacketSize0 : 64, setup, NULL, 0) < 0)
		return;

	memset(dev, 0, sizeof(*dev));
	dev->Connected = true;
	dev->Port = port;
	dev->Address = addr;
	dev->InterfaceClass = desc.DeviceClass;
	dev->MaxPacket0 = desc.MaxPacketSize0 ? desc.MaxPacketSize0 : 64;
	dev->VendorId = EhciSwap16(desc.VendorId);
	dev->ProductId = EhciSwap16(desc.ProductId);
}

void EhciScanPorts(EhciState* state)
{
	for (u8 port = 0; port < state->PortCount; port++)
	{
		u32 portsc = EhciRegRead(EHCI_REG_PORTSC(port));
		if (portsc & EHCI_PORT_CSC)
			EhciRegWrite(EHCI_REG_PORTSC(port), (portsc & ~EHCI_PORT_W1C_BITS) | EHCI_PORT_CSC);

		if ((portsc & EHCI_PORT_CCS) == 0)
		{
			DetachPortDevice(state, port);
		}
		else if ((portsc & EHCI_PORT_OWNER) == 0)
		{
			bool alreadyPresent = false;
			for (u32 i = 0; i < EHCI_MAX_DEVICES; i++)
			{
				if (state->Devices[i].Connected && state->Devices[i].Port == port)
				{
					alreadyPresent = true;
					break;
				}
			}
			if (!alreadyPresent)
				EnumeratePort(state, port);
		}
	}
}

s32 EhciHardwareInit(EhciState* state)
{
	// Hollywood USB 2.0 chicken bits
	EhciRegWrite(EHCI_REG_CHICKEN, EhciRegRead(EHCI_REG_CHICKEN) | EHCI_CHICKENBITS_INIT);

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
	for (u32 i = 0; i < 1024; i++)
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
	EhciRegWrite(EHCI_REG_USBSTS, 0x3FU);
	EhciRegWrite(EHCI_REG_USBINTR, EHCI_STS_INT | EHCI_STS_ERR | EHCI_STS_PCD | EHCI_STS_HSE | EHCI_STS_IAA);
	EhciRegWrite(EHCI_REG_USBCMD, EHCI_CMD_RUN | EHCI_CMD_ASE);
	EhciRegWrite(EHCI_REG_CONFIGFLAG, 1U);

	// Power on all root hub ports
	for (u8 port = 0; port < state->PortCount; port++)
	{
		u32 portsc = EhciRegRead(EHCI_REG_PORTSC(port));
		EhciRegWrite(EHCI_REG_PORTSC(port), (portsc & ~EHCI_PORT_W1C_BITS) | EHCI_PORT_POWER);
	}

	return IPC_SUCCESS;
}

s32 EhciSuspendPort(EhciState* state, u8 port)
{
	if (port >= state->PortCount)
		return IPC_EINVAL;
	u32 portsc = EhciRegRead(EHCI_REG_PORTSC(port));
	EhciRegWrite(EHCI_REG_PORTSC(port), (portsc & ~EHCI_PORT_W1C_BITS) | EHCI_PORT_SUSPEND);
	return IPC_SUCCESS;
}

s32 EhciResumePort(EhciState* state, u8 port)
{
	if (port >= state->PortCount)
		return IPC_EINVAL;
	u32 portsc = EhciRegRead(EHCI_REG_PORTSC(port));
	EhciRegWrite(EHCI_REG_PORTSC(port), (portsc & ~(EHCI_PORT_SUSPEND | EHCI_PORT_W1C_BITS)) | EHCI_PORT_RESUME);
	portsc = EhciRegRead(EHCI_REG_PORTSC(port));
	EhciRegWrite(EHCI_REG_PORTSC(port), portsc & ~(EHCI_PORT_RESUME | EHCI_PORT_W1C_BITS));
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
