/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	integration_test - end-to-end cross-module IPC integration tests in armsim:
	  1. Real SSL (/dev/net/ssl) <-> Real SO (/dev/net/ip/top) TCP loopback
	  2. Real USBv5 (/dev/usb/ven) <-> Real EHCI (/dev/usb/ehc) QH/qTD engine
	  3. Real WD (/dev/net/wd/command) <-> Real WL (/dev/wl0) SDIO1 BCM4318 engine

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/ehci.h>
#include <ios/errno.h>
#include <ios/iosc.h>
#include <ios/ipc.h>
#include <ios/irq.h>
#include <ios/keyring.h>
#include <ios/sha.h>
#include <ios/so.h>
#include <ios/ssl.h>
#include <ios/syscalls.h>
#include <ios/usbv5.h>
#include <ios/wd.h>
#include <ios/wl.h>
#include <string.h>

#include "runtime/test.h"

u32 EhciMockRegs[0x40] ALIGNED(32);
u8 EhciMockDmaPool[0x2000] ALIGNED(4096);
u32 WlMockRegs[0x40] ALIGNED(32);

#include "ehci.h"
#include "so.h"
#include "ssl.h"
#include "usbv5.h"
#include "wd.h"
#include "wl.h"

// ---- Real module instances wired together by an in-process IOS IPC router ----

static SoState g_so;
static SslState g_ssl;
static EhciState g_ehci;
static UsbV5State g_usbv5;
static WlState g_wl;
static WdState g_wd;

static void* g_qSo[16];
static void* g_qSsl[16];
static void* g_qEhci[16];
static void* g_qEhciIrq[8];
static void* g_qUsbV5[16];
static void* g_qWl[16];
static void* g_qWlIrq[8];
static void* g_qWd[16];

// Synchronous IPC reply capture (supports nested cross-module syscalls!)
static s32 g_replyStack[8];
static u32 g_replyDepth;
static s32 g_nextQueueId;

typedef enum
{
	ModNone = 0,
	ModSo,
	ModSsl,
	ModEhci,
	ModUsbV5,
	ModWl,
	ModWd,
} ModuleTag;

typedef struct
{
	bool Open;
	ModuleTag Owner;
	s32 InnerFd;
} RouterFd;

#define ROUTER_MAX_FDS 32U
static RouterFd g_fds[ROUTER_MAX_FDS];

static s32 DispatchToModule(ModuleTag mod, IpcMessage* msg)
{
	u32 depth = g_replyDepth++;
	g_replyStack[depth] = IPC_EINVAL;

	switch (mod)
	{
		case ModSo:
			SoProcessMessage(&g_so, msg);
			break;
		case ModSsl:
			SslProcessMessage(&g_ssl, msg);
			break;
		case ModEhci:
			EhciProcessMessage(&g_ehci, msg);
			break;
		case ModUsbV5:
			UsbV5ProcessMessage(&g_usbv5, msg);
			break;
		case ModWl:
			WlProcessMessage(&g_wl, msg);
			break;
		case ModWd:
			WdProcessMessage(&g_wd, msg);
			break;
		default:
			break;
	}

	g_replyDepth--;
	return g_replyStack[depth];
}

// ---- Minimal hardware simulation for EHCI & WL registers ----

static u8 g_ehciBulkBuf[128];
static u32 g_ehciBulkLen;
static u8 g_wlCccr[0x20];
static u8 g_wlFn1[0x20];
static u8 g_wlFifo[128];
static u32 g_wlFifoLen;
static u32 g_wlStatus;

void EhciMockWrite32(u32 reg, u32 val)
{
	u32 off = reg - EHCI_HW_BASE;
	if (off == 0x10)
	{
		if (val & EHCI_CMD_IAAD)
			EhciMockRegs[0x14 / 4U] |= EHCI_STS_IAA;
		EhciMockRegs[off / 4U] = val & ~(EHCI_CMD_RESET | EHCI_CMD_IAAD);
		return;
	}
	if (off == 0x14)
	{
		EhciMockRegs[off / 4U] &= ~(val & 0x3FU);
		return;
	}
	if (off >= 0x54 && off < 0x64)
	{
		u32 cur = EhciMockRegs[off / 4U];
		bool wasRst = (cur & EHCI_PORT_RESET) != 0;
		bool nowRst = (val & EHCI_PORT_RESET) != 0;
		u32 next = (cur & (EHCI_PORT_CCS | EHCI_PORT_LS_MASK)) |
		           (val & ~(EHCI_PORT_CCS | EHCI_PORT_LS_MASK | EHCI_PORT_W1C_BITS));
		if (wasRst && !nowRst && (cur & EHCI_PORT_CCS))
			next |= EHCI_PORT_PE;
		EhciMockRegs[off / 4U] = next;
		return;
	}
	EhciMockRegs[off / 4U] = val;
}

static void SimulateEhci(void)
{
	u32 headAddr = EhciMockRegs[0x28 / 4U];
	if (headAddr == 0)
		return;
	EhciQh* head = (EhciQh*)headAddr;
	u32 nextLink = EhciSwap32(head->HorizontalLink) & ~0x1FU;
	if (nextLink == headAddr || nextLink == 0)
		return;

	EhciQh* work = (EhciQh*)nextLink;
	u8 epNum = (u8)((EhciSwap32(work->EpChar) >> 8) & 0x0FU);
	u32 qtdAddr = EhciSwap32(work->Overlay.NextQtd);
	u8 setup[8] = { 0 };
	bool hasSetup = false;

	while ((qtdAddr & EHCI_LINK_TERMINATE) == 0 && qtdAddr != 0)
	{
		EhciQtd* qtd = (EhciQtd*)qtdAddr;
		u32 tok = EhciSwap32(qtd->Token);
		if ((tok & EHCI_QTD_STS_ACTIVE) == 0)
			break;

		u32 pid = tok & (3U << 8);
		u32 len = (tok >> 16) & 0x7FFFU;
		u8* buf = (u8*)EhciSwap32(qtd->Buffer[0]);

		if (pid == EHCI_QTD_PID_SETUP && buf != NULL && len == 8)
		{
			memcpy(setup, buf, 8);
			hasSetup = true;
		}
		else if (epNum == 0 && hasSetup && pid == EHCI_QTD_PID_IN && buf != NULL)
		{
			if (setup[1] == USB_REQ_GET_DESCRIPTOR && setup[3] == USB_DT_DEVICE)
			{
				UsbDeviceDescriptor d;
				memset(&d, 0, sizeof(d));
				d.Length = sizeof(d);
				d.DescriptorType = USB_DT_DEVICE;
				d.USB = EhciSwap16(0x0200);
				d.MaxPacketSize0 = 64;
				d.VendorId = EhciSwap16(0x0781);
				d.ProductId = EhciSwap16(0x5567);
				d.NumberOfConfigurations = 1;
				memcpy(buf, &d, len < sizeof(d) ? len : sizeof(d));
			}
			else if (setup[1] == USB_REQ_GET_DESCRIPTOR && setup[3] == USB_DT_CONFIG)
			{
				static const u8 configuration[] = {
					9, USB_DT_CONFIG,    32, 0, 1, 1, 0, 0x80, 50,
					9, USB_DT_INTERFACE, 0,  0, 2, USB_DEVICE_CLASS_MASS_STORAGE, 6, 0x50, 0,
				};
				memcpy(buf, configuration, len < sizeof(configuration) ? len : sizeof(configuration));
			}
		}
		else if (epNum != 0 && pid == EHCI_QTD_PID_OUT && buf != NULL)
		{
			u32 n = len < sizeof(g_ehciBulkBuf) ? len : sizeof(g_ehciBulkBuf);
			memcpy(g_ehciBulkBuf, buf, n);
			g_ehciBulkLen = n;
		}
		else if (epNum != 0 && pid == EHCI_QTD_PID_IN && buf != NULL)
		{
			u32 n = len < g_ehciBulkLen ? len : g_ehciBulkLen;
			memcpy(buf, g_ehciBulkBuf, n);
		}

		tok &= ~(EHCI_QTD_STS_ACTIVE | (0x7FFFU << 16));
		qtd->Token = EhciSwap32(tok);
		work->Overlay.Token = qtd->Token;
		qtdAddr = EhciSwap32(qtd->NextQtd);
	}
	EhciMockRegs[0x14 / 4U] |= EHCI_STS_INT;
}

static void WlSet16(u32 reg, u16 val)
{
	u32 idx = (reg & ~3U) / 4U;
	u32 sh = (reg & 2U) * 8U;
	WlMockRegs[idx] = (WlMockRegs[idx] & ~(0xFFFFU << sh)) | ((u32)val << sh);
}

static u16 WlGet16(u32 reg)
{
	u32 idx = (reg & ~3U) / 4U;
	u32 sh = (reg & 2U) * 8U;
	return (u16)((WlMockRegs[idx] >> sh) & 0xFFFFU);
}

void WlMockOnWrite(u32 reg, u32 width UNUSED, u32 val)
{
	if (reg == WL_REG_SOFTWARE_RESET && (val & WL_SW_RESET_ALL))
	{
		memset(WlMockRegs, 0, sizeof(WlMockRegs));
		return;
	}
	if (reg == WL_REG_CLOCK_CTL && (val & WL_CLK_INT_EN))
	{
		WlSet16(WL_REG_CLOCK_CTL, (u16)(val | WL_CLK_INT_STABLE));
		return;
	}
	// Every write reaches the controller as a whole word
	if ((reg & ~3U) == WL_REG_NINTR_STATUS)
	{
		g_wlStatus &= ~WlMockRegs[WL_REG_NINTR_STATUS / 4U];
		WlMockRegs[WL_REG_NINTR_STATUS / 4U] = g_wlStatus;
		return;
	}
	if ((reg & ~3U) == WL_REG_TRANSFER_MODE)
	{
		u8 cmd = (u8)((WlMockRegs[WL_REG_TRANSFER_MODE / 4U] >> 24) & 0x3FU);
		u32 arg = WlMockRegs[WL_REG_ARGUMENT / 4U];
		if (cmd == SDIO_CMD_SEND_OP_COND)
			WlMockRegs[WL_REG_RESPONSE0 / 4U] = 0xA0200000U;
		else if (cmd == SDIO_CMD_SEND_REL_ADDR)
			WlMockRegs[WL_REG_RESPONSE0 / 4U] = 0x43180000U;
		else if (cmd == SDIO_CMD_IO_RW_DIRECT)
		{
			bool wr = (arg >> 31) != 0;
			u8 fn = (u8)((arg >> 28) & 7U);
			u32 addr = (arg >> 9) & 0x1FFFFU;
			u8 d = (u8)(arg & 0xFFU);
			u8* bank = (fn == 0) ? g_wlCccr : g_wlFn1;
			if (addr < 0x20U)
			{
				if (wr)
					bank[addr] = d;
				else
					d = bank[addr];
			}
			WlMockRegs[WL_REG_RESPONSE0 / 4U] = d;
		}
		else if (cmd == SDIO_CMD_IO_RW_EXT)
		{
			bool wr = (arg >> 31) != 0;
			u32 len = WlGet16(WL_REG_BLOCK_SIZE) & 0x0FFFU;
			u8* dma = (u8*)WlMockRegs[WL_REG_DMA_ADDR / 4U];
			if (wr)
			{
				u32 n = len < sizeof(g_wlFifo) ? len : sizeof(g_wlFifo);
				memcpy(g_wlFifo, dma, n);
				g_wlFifoLen = n;
			}
			else
			{
				u32 n = len < g_wlFifoLen ? len : g_wlFifoLen;
				memcpy(dma, g_wlFifo, n);
			}
		}
		g_wlStatus = WL_NINTR_CMD_COMPLETE | WL_NINTR_XFER_COMPLETE;
		WlMockRegs[WL_REG_NINTR_STATUS / 4U] = g_wlStatus;
	}
}

// ---- IOSC software crypto backing for SSL ----

static u8 g_keys[16][20];
static bool g_keyUsed[16];

s32 OSIOSCGenerateRandom(void* data, u32 size)
{
	u8* p = (u8*)data;
	for (u32 i = 0; i < size; i++)
		p[i] = (u8)(0x21 + i);
	return IPC_SUCCESS;
}

s32 OSIOSCCreateObject(u32* keyHandle, u32 type UNUSED, u32 subtype UNUSED)
{
	for (u32 i = 1; i < 16; i++)
	{
		if (!g_keyUsed[i])
		{
			g_keyUsed[i] = true;
			*keyHandle = i;
			return IPC_SUCCESS;
		}
	}
	return IPC_ENOMEM;
}

s32 OSIOSCDeleteObject(u32 keyHandle)
{
	if (keyHandle < 16)
		g_keyUsed[keyHandle] = false;
	return IPC_SUCCESS;
}

s32 OSIOSCImportSecretKey(u32 importedHandle, u32 verifyHandle UNUSED, u32 decryptHandle UNUSED,
                          IOSCSecretKeySecurity flag UNUSED, const u8* signBuffer UNUSED, const u8* ivData UNUSED,
                          const u8* keyBuffer)
{
	memcpy(g_keys[importedHandle], keyBuffer, 16);
	return IPC_SUCCESS;
}

static void SimpleHash(const u8* key, u32 klen, const u8* data, u32 len, u8 out[20])
{
	u8 acc[20];
	for (u32 i = 0; i < 20; i++)
		acc[i] = (u8)(0x55 + i);
	for (u32 i = 0; i < klen; i++)
		acc[i % 20] ^= key[i];
	for (u32 i = 0; i < len; i++)
		acc[i % 20] = (u8)(acc[i % 20] + data[i] + (u8)i);
	memcpy(out, acc, 20);
}

s32 OSIOSCGenerateHash(IOSCHashContext* ctx UNUSED, const void* in, u32 len, u32 flag, void* digest)
{
	if (flag == FinalizeShaState && digest != NULL)
		SimpleHash(NULL, 0, (const u8*)in, len, (u8*)digest);
	return IPC_SUCCESS;
}

s32 OSIOSCGenerateBlockMAC(IOSCHashContext* ctx UNUSED, const void* in, u32 len, const void* c UNUSED, u32 cl UNUSED,
                           u32 keyHandle, HMacCommandType cmd, void* signData)
{
	if (cmd == (HMacCommandType)2 && signData != NULL)
		SimpleHash(g_keys[keyHandle], 16, (const u8*)in, len, (u8*)signData);
	return IPC_SUCCESS;
}

s32 OSIOSCEncrypt(u32 keyHandle, void* ivData, const void* inBuf, u32 len, void* outBuf)
{
	u8 prev[16];
	memcpy(prev, ivData, 16);
	const u8* in = (const u8*)inBuf;
	u8* out = (u8*)outBuf;
	for (u32 off = 0; off < len; off += 16)
	{
		for (u32 b = 0; b < 16; b++)
			out[off + b] = (u8)(in[off + b] ^ prev[b] ^ g_keys[keyHandle][b]);
		memcpy(prev, out + off, 16);
	}
	memcpy(ivData, prev, 16);
	return IPC_SUCCESS;
}

s32 OSIOSCDecrypt(u32 keyHandle, void* ivData, const void* inBuf, u32 len, void* outBuf)
{
	u8 prev[16];
	memcpy(prev, ivData, 16);
	const u8* in = (const u8*)inBuf;
	u8* out = (u8*)outBuf;
	for (u32 off = 0; off < len; off += 16)
	{
		u8 next[16];
		memcpy(next, in + off, 16);
		for (u32 b = 0; b < 16; b++)
			out[off + b] = (u8)(in[off + b] ^ g_keys[keyHandle][b] ^ prev[b]);
		memcpy(prev, next, 16);
	}
	memcpy(ivData, prev, 16);
	return IPC_SUCCESS;
}

// ---- Cross-module IOS syscall router ----

static ModuleTag RoutePath(const char* path)
{
	if (strncmp(path, SO_DEVICE_PATH, strlen(SO_DEVICE_PATH)) == 0)
		return ModSo;
	if (strncmp(path, SSL_DEVICE_PATH, strlen(SSL_DEVICE_PATH)) == 0)
		return ModSsl;
	if (strncmp(path, EHCI_DEVICE_PATH, strlen(EHCI_DEVICE_PATH)) == 0)
		return ModEhci;
	if (strncmp(path, USBV5_VEN_PATH, strlen(USBV5_VEN_PATH)) == 0 ||
	    strncmp(path, USBV5_HID_PATH, strlen(USBV5_HID_PATH)) == 0)
		return ModUsbV5;
	if (strncmp(path, WL_DEVICE_PATH, strlen(WL_DEVICE_PATH)) == 0)
		return ModWl;
	if (strncmp(path, WD_DEVICE_PATH, strlen(WD_DEVICE_PATH)) == 0)
		return ModWd;
	return ModNone;
}

s32 OSOpenFD(const char* path, int mode)
{
	ModuleTag owner = RoutePath(path);
	if (owner == ModNone)
		return IPC_ENOENT;

	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	msg.Request.Message.Open.Mode = (u32)mode;
	s32 innerFd = DispatchToModule(owner, &msg);
	if (innerFd < 0)
		return innerFd;

	for (u32 i = 0; i < ROUTER_MAX_FDS; i++)
	{
		if (!g_fds[i].Open)
		{
			g_fds[i].Open = true;
			g_fds[i].Owner = owner;
			g_fds[i].InnerFd = innerFd;
			return (s32)i;
		}
	}
	return IPC_EMAX;
}

s32 OSCloseFD(s32 fd)
{
	if (fd < 0 || fd >= (s32)ROUTER_MAX_FDS || !g_fds[fd].Open)
		return IPC_EINVAL;
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_CLOSE;
	msg.Request.FileDescriptor = g_fds[fd].InnerFd;
	s32 ret = DispatchToModule(g_fds[fd].Owner, &msg);
	g_fds[fd].Open = false;
	return ret;
}

s32 OSIoctlFD(s32 fd, u32 requestId, void* inBuf, u32 inLen, void* outBuf, u32 outLen)
{
	if (fd < 0 || fd >= (s32)ROUTER_MAX_FDS || !g_fds[fd].Open)
		return IPC_EINVAL;
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTL;
	msg.Request.FileDescriptor = g_fds[fd].InnerFd;
	msg.Request.Message.Ioctl.Ioctl = requestId;
	msg.Request.Message.Ioctl.InputBuffer = inBuf;
	msg.Request.Message.Ioctl.InputLength = inLen;
	msg.Request.Message.Ioctl.IoBuffer = outBuf;
	msg.Request.Message.Ioctl.IoLength = outLen;
	return DispatchToModule(g_fds[fd].Owner, &msg);
}

s32 OSIoctlvFD(s32 fd, u32 requestId, u32 inCount, u32 ioCount, IoctlvMessageData* vectors)
{
	if (fd < 0 || fd >= (s32)ROUTER_MAX_FDS || !g_fds[fd].Open)
		return IPC_EINVAL;
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = g_fds[fd].InnerFd;
	msg.Request.Message.Ioctlv.Ioctl = requestId;
	msg.Request.Message.Ioctlv.InputArgc = inCount;
	msg.Request.Message.Ioctlv.IoArgc = ioCount;
	msg.Request.Message.Ioctlv.MessageData = vectors;
	return DispatchToModule(g_fds[fd].Owner, &msg);
}

s32 OSResourceReply(IpcMessage* msg UNUSED, s32 ret)
{
	if (g_replyDepth > 0)
		g_replyStack[g_replyDepth - 1U] = ret;
	return IPC_SUCCESS;
}

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED) { return ++g_nextQueueId; }
s32 OSCreateTimer(u32 delay UNUSED, u32 period UNUSED, const s32 qid UNUSED, void* msg UNUSED) { return 0; }
s32 OSRestartTimer(s32 id UNUSED, u32 delay UNUSED, u32 period UNUSED) { return IPC_SUCCESS; }
s32 OSStopTimer(s32 id UNUSED) { return IPC_SUCCESS; }
s32 OSSendMessage(s32 qid UNUSED, void* msg UNUSED, MessageQueueFlags flags UNUSED) { return IPC_SUCCESS; }
s32 OSRegisterResourceManager(const char* path UNUSED, const s32 qid UNUSED) { return IPC_SUCCESS; }
s32 OSRegisterEventHandler(u8 dev UNUSED, s32 qid UNUSED, void* msg UNUSED) { return IPC_SUCCESS; }
s32 OSClearAndEnableEvent(u32 ev) { if (ev == IRQ_EHCI) SimulateEhci(); return IPC_SUCCESS; }
s32 OSClearAndEnableSDInterrupt(u8 sdio UNUSED) { return IPC_SUCCESS; }
s32 OSReceiveMessage(s32 qid UNUSED, void* msg, MessageQueueFlags flags UNUSED)
{
	SimulateEhci();
	if (msg != NULL)
		*(void**)msg = (void*)1;
	return IPC_SUCCESS;
}
s32 OSGetIOSCData(u32 h, u32* v) { if (h == KEYRING_CONST_NG_ID && v) { *v = 0x00AABBCCU; return IPC_SUCCESS; } return IPC_EINVAL; }
void OSDCFlushRange(const void* s UNUSED, u32 n UNUSED) {}
void OSDCInvalidateRange(const void* s UNUSED, u32 n UNUSED) {}
void OSAhbFlushFrom(AHBDEV d UNUSED) {}
void OSAhbFlushTo(AHBDEV d UNUSED) {}
u32 OSVirtualToPhysical(u32 addr) { return addr; }

// ---- End-to-End Integration Tests ----

static void TestSslOverRealSoTcpLoopback(void)
{
	s32 soFd = OSOpenFD(SO_DEVICE_PATH, 0);
	s32 sslFd = OSOpenFD(SSL_DEVICE_PATH, 0);
	CHECK(soFd >= 0 && sslFd >= 0);

	// Create real TCP listener + client sockets inside SO
	u32 streamArgs[3] = { SO_AF_INET, SO_SOCK_STREAM, 0 };
	s32 listener = OSIoctlFD(soFd, IOCTL_SO_SOCKET, streamArgs, sizeof(streamArgs), NULL, 0);
	s32 client = OSIoctlFD(soFd, IOCTL_SO_SOCKET, streamArgs, sizeof(streamArgs), NULL, 0);
	CHECK(listener >= 0 && client >= 0);

	u8 bindBuf[16];
	SoSockAddrIn addr = { sizeof(SoSockAddrIn), SO_AF_INET, 443, SO_DEFAULT_HOSTID };
	u32 hasAddr = 1;
	memcpy(bindBuf, &listener, 4);
	memcpy(bindBuf + 4, &hasAddr, 4);
	memcpy(bindBuf + 8, &addr, sizeof(addr));
	CHECK_EQUAL(OSIoctlFD(soFd, IOCTL_SO_BIND, bindBuf, sizeof(bindBuf), NULL, 0), SO_OK);

	u32 listenArgs[2] = { (u32)listener, 2 };
	CHECK_EQUAL(OSIoctlFD(soFd, IOCTL_SO_LISTEN, listenArgs, sizeof(listenArgs), NULL, 0), SO_OK);

	memcpy(bindBuf, &client, 4);
	CHECK_EQUAL(OSIoctlFD(soFd, IOCTL_SO_CONNECT, bindBuf, sizeof(bindBuf), NULL, 0), SO_OK);
	SoSockAddrIn peer;
	s32 server = OSIoctlFD(soFd, IOCTL_SO_ACCEPT, &listener, 4, &peer, sizeof(peer));
	CHECK(server >= 0);

	// Pre-queue a TLS ServerHello + Certificate(CN="*.wii.com") from server socket into client's SO RX ring!
	u8 srvHello[SSL_RECORD_HDR_LEN + 80];
	memset(srvHello, 0, sizeof(srvHello));
	srvHello[0] = TLS_REC_HANDSHAKE;
	srvHello[1] = 0x03;
	srvHello[2] = 0x01;
	srvHello[5] = TLS_HS_SERVER_HELLO;
	srvHello[8] = 38;
	memset(srvHello + 11, 0x99, 32);
	u32 cOff = SSL_RECORD_HDR_LEN + 42;
	const char* cn = "*.wii.com";
	srvHello[cOff] = TLS_HS_CERTIFICATE;
	srvHello[cOff + 4] = 0x06;
	srvHello[cOff + 5] = 0x03;
	srvHello[cOff + 6] = 0x55;
	srvHello[cOff + 7] = 0x04;
	srvHello[cOff + 8] = 0x03;
	srvHello[cOff + 9] = 0x0C;
	srvHello[cOff + 10] = (u8)strlen(cn);
	memcpy(srvHello + cOff + 11, cn, strlen(cn));
	u32 srvHelloLen = cOff + 11 + strlen(cn);

	u32 sendParams[3] = { (u32)server, 0, 0 };
	IoctlvMessageData srvSend[2] = { { srvHello, srvHelloLen }, { sendParams, sizeof(sendParams) } };
	CHECK_EQUAL(OSIoctlvFD(soFd, IOCTLV_SO_SENDTO, 2, 0, srvSend), (s32)srvHelloLen);

	// Drive real SSL_NEW -> SSL_CONNECT -> SSL_HANDSHAKE -> SSL_WRITE over the real SO TCP socket!
	u32 outBuf[8] ALIGNED(32);
	u32 verifyOpt[8] ALIGNED(32) = { SSL_VERIFY_COMMON_NAME };
	char host[32] ALIGNED(32) = "nus.wii.com";
	IoctlvMessageData newV[3] = { { outBuf, 32 }, { verifyOpt, 32 }, { host, sizeof(host) } };
	CHECK_EQUAL(OSIoctlvFD(sslFd, IOCTLV_SSL_NEW, 1, 2, newV), IPC_SUCCESS);
	u32 ctxBuf[8] ALIGNED(32) = { outBuf[0] };

	u32 sockBuf[8] ALIGNED(32) = { (u32)client };
	IoctlvMessageData connV[3] = { { outBuf, 32 }, { ctxBuf, 32 }, { sockBuf, 32 } };
	CHECK_EQUAL(OSIoctlvFD(sslFd, IOCTLV_SSL_CONNECT, 1, 2, connV), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);

	IoctlvMessageData hsV[2] = { { outBuf, 32 }, { ctxBuf, 32 } };
	CHECK_EQUAL(OSIoctlvFD(sslFd, IOCTLV_SSL_HANDSHAKE, 1, 1, hsV), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);

	// Server socket now holds ClientHello + ClientKeyExchange + ChangeCipherSpec from SSL!
	u8 wire[256];
	u32 recvParams[2] = { (u32)server, 0 };
	IoctlvMessageData srvRecv[2] = { { recvParams, sizeof(recvParams) }, { wire, sizeof(wire) } };
	s32 hsBytes = OSIoctlvFD(soFd, IOCTLV_SO_RECVFROM, 1, 1, srvRecv);
	CHECK(hsBytes > 100);
	CHECK_EQUAL(wire[0], TLS_REC_HANDSHAKE);
	CHECK_EQUAL(wire[5], TLS_HS_CLIENT_HELLO);

	// SSL_WRITE encrypts and sends TLS application_data straight through SO to server socket!
	const char http[] = "GET /tmd HTTP/1.0";
	IoctlvMessageData wrV[3] = { { outBuf, 32 }, { ctxBuf, 32 }, { (void*)http, sizeof(http) - 1 } };
	CHECK_EQUAL(OSIoctlvFD(sslFd, IOCTLV_SSL_WRITE, 1, 2, wrV), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], (s32)(sizeof(http) - 1));

	s32 appBytes = OSIoctlvFD(soFd, IOCTLV_SO_RECVFROM, 1, 1, srvRecv);
	CHECK_EQUAL(appBytes, (s32)(SSL_RECORD_HDR_LEN + 48U));
	CHECK_EQUAL(wire[0], TLS_REC_APPLICATION_DATA);
	CHECK(memcmp(wire + SSL_RECORD_HDR_LEN, http, sizeof(http) - 1) != 0);

	CHECK_EQUAL(OSIoctlvFD(sslFd, IOCTLV_SSL_SHUTDOWN, 1, 1, hsV), IPC_SUCCESS);
	OSCloseFD(sslFd);
	OSCloseFD(soFd);
}

static void TestUsbV5OverRealEhci(void)
{
	s32 venFd = OSOpenFD(USBV5_VEN_PATH, 0);
	CHECK(venFd >= 0);

	// USBv5 automatically queries real EHCI GETDEVLIST and discovers 0781:5567!
	UsbV5DeviceEntry entries[8] ALIGNED(32);
	s32 count = OSIoctlFD(venFd, USBV5_IOCTL_GETDEVICECHANGE, NULL, 0, entries, sizeof(entries));
	CHECK_EQUAL(count, 1);
	CHECK_EQUAL(entries[0].VendorId, 0x0781U);
	CHECK_EQUAL(entries[0].ProductId, 0x5567U);

	// Resume via USBv5 -> forwards to real EHCI RESUMEDEV
	u32 resumeArgs[8] ALIGNED(32) = { (u32)entries[0].DeviceId, 0, 1 };
	CHECK_EQUAL(OSIoctlFD(venFd, USBV5_IOCTL_SUSPEND_RESUME, resumeArgs, sizeof(resumeArgs), NULL, 0), IPC_SUCCESS);

	// Bulk OUT then Bulk IN via USBv5 -> real EHCI QH/qTD DMA!
	UsbV5RequestHeader hdr ALIGNED(32);
	memset(&hdr, 0, sizeof(hdr));
	hdr.DeviceId = entries[0].DeviceId;
	hdr.Bulk.Endpoint = 0x02;
	hdr.Bulk.Length = 24;
	u8 tx[24] ALIGNED(32);
	u8 rx[24] ALIGNED(32);
	for (u32 i = 0; i < 24; i++)
		tx[i] = (u8)(0x60 + i);
	memset(rx, 0, sizeof(rx));

	IoctlvMessageData outV[2] = { { &hdr, sizeof(hdr) }, { tx, sizeof(tx) } };
	CHECK_EQUAL(OSIoctlvFD(venFd, USBV5_IOCTL_BULKMSG, 1, 1, outV), 24);

	hdr.Bulk.Endpoint = 0x81;
	IoctlvMessageData inV[2] = { { &hdr, sizeof(hdr) }, { rx, sizeof(rx) } };
	CHECK_EQUAL(OSIoctlvFD(venFd, USBV5_IOCTL_BULKMSG, 1, 1, inV), 24);
	CHECK_BYTES(rx, tx, 24);

	OSCloseFD(venFd);
}

static void TestWdOverRealWlSdio1(void)
{
	s32 wdFd = OSOpenFD(WD_DEVICE_PATH, WD_MODE_INFRASTRUCTURE);
	CHECK(wdFd >= 0);

	// WD GET_INFO queries real WL -> gets real BCM4318 Chip ID 0x4318 & NG_ID MAC!
	WdInfo info ALIGNED(32);
	IoctlvMessageData infoV[1] = { { &info, sizeof(info) } };
	CHECK_EQUAL(OSIoctlvFD(wdFd, IOCTLV_WD_GET_INFO, 0, 1, infoV), IPC_SUCCESS);
	CHECK_EQUAL(info.ChipId, WL_BCM4318_CHIP_ID);
	CHECK_EQUAL(info.MacAddress[3], 0xAAU);
	CHECK_EQUAL(info.MacAddress[5], 0xCCU);

	// WD ASSOC -> real WL ASSOC -> WD GET_LINKSTATE == 1!
	WlAssocRequest req;
	memset(&req, 0, sizeof(req));
	req.Channel = 6;
	req.SsidLength = 6;
	memcpy(req.Ssid, "WiiNet", 6);
	IoctlvMessageData assocV[1] = { { &req, sizeof(req) } };
	CHECK_EQUAL(OSIoctlvFD(wdFd, IOCTLV_WD_ASSOC, 1, 0, assocV), IPC_SUCCESS);
	CHECK_EQUAL(OSIoctlvFD(wdFd, IOCTLV_WD_GET_LINKSTATE, 0, 0, NULL), 1);

	// WD MP_SEND_FRAME -> real WL CMD53 DMA into BCM4318 FIFO!
	u8 frame[32] ALIGNED(32);
	for (u32 i = 0; i < 32; i++)
		frame[i] = (u8)(0xC0 + i);
	IoctlvMessageData txV[1] = { { frame, sizeof(frame) } };
	CHECK_EQUAL(OSIoctlvFD(wdFd, IOCTLV_WD_MP_SEND_FRAME, 1, 0, txV), 32);
	CHECK_EQUAL(g_wlFifoLen, 32U);
	CHECK_BYTES(g_wlFifo, frame, 32);

	OSCloseFD(wdFd);
}

int main(void)
{
	// Configure mock EHCI port 0 (High-Speed 0781:5567) & BCM4318 Chip ID (0x4318)
	EhciMockRegs[0x04 / 4U] = 0x00001004U;
	EhciMockRegs[0x54 / 4U] = EHCI_PORT_CCS | EHCI_PORT_CSC;
	g_wlFn1[BCM_FN1_CHIPID_LO] = 0x18;
	g_wlFn1[BCM_FN1_CHIPID_HI] = 0x43;

	CHECK_EQUAL(SoInit(&g_so, g_qSo, 16), IPC_SUCCESS);
	CHECK_EQUAL(SslInit(&g_ssl, g_qSsl, 16), IPC_SUCCESS);
	CHECK_EQUAL(EhciInit(&g_ehci, g_qEhci, 16, g_qEhciIrq, 8), IPC_SUCCESS);
	CHECK_EQUAL(UsbV5Init(&g_usbv5, g_qUsbV5, 16), IPC_SUCCESS);
	CHECK_EQUAL(WlInit(&g_wl, g_qWl, 16, g_qWlIrq, 8), IPC_SUCCESS);
	CHECK_EQUAL(WdInit(&g_wd, g_qWd, 16), IPC_SUCCESS);

	TestSslOverRealSoTcpLoopback();
	TestUsbV5OverRealEhci();
	TestWdOverRealWlSdio1();
	return TestFinish("integration");
}
