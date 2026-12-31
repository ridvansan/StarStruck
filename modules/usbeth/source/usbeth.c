/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	usbeth - Wii USB LAN Adapter ASIX AX88772 (/dev/net/usbeth/top) resource manager

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ehci.h>
#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/printk.h>
#include <ios/syscalls.h>
#include <string.h>
#include <usb/usb.h>

#include "usbeth.h"

#ifndef USBETH_TEST_BUILD
static UsbEthState _usbEthState;
static void* _usbEthQueueBuffer[16] ALIGNED(16);
#endif

static u8 _usbEthFrameBuf[4U + USBETH_MAX_FRAME_SIZE + 4U] ALIGNED(32);

static s32 AxControl(s32 usbFd, u8 reqType, u8 cmd, u16 value, u16 index, void* data, u16 len)
{
	u16 leVal = __builtin_bswap16(value);
	u16 leIdx = __builtin_bswap16(index);
	u16 leLen = __builtin_bswap16(len);
	u8 ep0 = 0;

	IoctlvMessageData vecs[7];
	vecs[0].Data = &reqType;
	vecs[0].Length = 1;
	vecs[1].Data = &cmd;
	vecs[1].Length = 1;
	vecs[2].Data = &leVal;
	vecs[2].Length = 2;
	vecs[3].Data = &leIdx;
	vecs[3].Length = 2;
	vecs[4].Data = &leLen;
	vecs[4].Length = 2;
	vecs[5].Data = &ep0;
	vecs[5].Length = 1;
	vecs[6].Data = data;
	vecs[6].Length = len;

	return OSIoctlvFD(usbFd, EHCI_IOCTL_CTRLMSG, 6, 1, vecs);
}

static s32 AxBulk(s32 usbFd, u8 endpoint, void* data, u16 len)
{
	IoctlvMessageData vecs[3];
	vecs[0].Data = &endpoint;
	vecs[0].Length = 1;
	vecs[1].Data = &len;
	vecs[1].Length = 2;
	vecs[2].Data = data;
	vecs[2].Length = len;

	return OSIoctlvFD(usbFd, EHCI_IOCTL_BLKMSG, 2, 1, vecs);
}

static s32 AxInitializeAdapter(UsbEthState* state)
{
	if (state->UsbFd < 0)
	{
		// Probe USB 2.0 (/dev/usb/ehc) first, then fall back to USB 1.1 (/dev/usb/oh0)
		state->UsbFd = OSOpenFD("/dev/usb/ehc/0b95/7720", 0);
		if (state->UsbFd < 0)
			state->UsbFd = OSOpenFD("/dev/usb/oh0/0b95/7720", 0);
		if (state->UsbFd < 0)
			return IPC_ENOENT;
	}

	// Standard ASIX AX88772 bring-up sequence:
	// 1. Enable GPIO power, select internal PHY (0x10), software reset
	AxControl(state->UsbFd, USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_WRITE_GPIOS, 0x00B0, 0, NULL, 0);
	AxControl(state->UsbFd, USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_SW_PHY_SELECT, 0x0001, 0, NULL, 0);
	AxControl(state->UsbFd, USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_SW_RESET, 0x0020, 0, NULL, 0);
	AxControl(state->UsbFd, USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_SW_RESET, 0x0008, 0, NULL, 0);

	// 2. Read 6-byte hardware Ethernet MAC address from AX88772 EEPROM/node ID
	u8 macBuf[8] ALIGNED(32);
	memset(macBuf, 0, sizeof(macBuf));
	s32 ret = AxControl(state->UsbFd, USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_READ_NODE_ID, 0, 0,
	                    macBuf, 6);
	if (ret < 8 + 6)
		return IOS_EIO;
	memcpy(state->MacAddr, macBuf, 6);

	// 3. Configure full-duplex 100Mbps medium mode & enable RX multicast/broadcast
	AxControl(state->UsbFd, USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_WRITE_MEDIUM_MODE, 0x0336, 0, NULL,
	          0);
	AxControl(state->UsbFd, USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_WRITE_RX_CTL, 0x0098, 0, NULL, 0);

	state->PhyAddr = 0x10;
	state->Initialized = true;
	return IPC_SUCCESS;
}

static bool AxPollLinkStatus(UsbEthState* state)
{
	if (!state->Initialized || state->UsbFd < 0)
		return false;

	AxControl(state->UsbFd, USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_SET_SW_MII, 0, 0, NULL, 0);
	u8 bmsrBuf[4] ALIGNED(32) = { 0 };
	s32 ret = AxControl(state->UsbFd, USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_READ_MII_REG,
	                    state->PhyAddr, AX_MII_BMSR, bmsrBuf, 2);
	AxControl(state->UsbFd, USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE, AX_CMD_SET_HW_MII, 0, 0, NULL, 0);
	if (ret < 8 + 2)
		return false;

	u16 bmsr = (u16)((u16)bmsrBuf[0] | ((u16)bmsrBuf[1] << 8));
	state->LinkUp = (bmsr & AX_BMSR_LINK_UP) != 0;
	return state->LinkUp;
}

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, USBETH_DEVICE_PATH) == 0)
		return USBETH_FD_HANDLE;

	return IPC_ENOENT;
}

static s32 HandleClose(const IpcRequest* request)
{
	if (request->FileDescriptor != USBETH_FD_HANDLE)
		return IPC_EINVAL;
	return IPC_SUCCESS;
}

static s32 HandleIoctl(UsbEthState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != USBETH_FD_HANDLE)
		return IPC_EINVAL;

	const IoctlMessage* ioctl = &request->Message.Ioctl;
	switch (ioctl->Ioctl)
	{
		case IOCTL_USBETH_INIT:
			return AxInitializeAdapter(state);

		case IOCTL_USBETH_GETMAC:
		{
			if (!state->Initialized || ioctl->IoBuffer == NULL || ioctl->IoLength < 6U)
				return IPC_EINVAL;
			memcpy(ioctl->IoBuffer, state->MacAddr, 6U);
			OSDCFlushRange(ioctl->IoBuffer, 6U);
			return IPC_SUCCESS;
		}

		case IOCTL_USBETH_GETLINK:
		{
			bool up = AxPollLinkStatus(state);
			if (ioctl->IoBuffer != NULL && ioctl->IoLength >= sizeof(u32))
			{
				*(u32*)ioctl->IoBuffer = up ? 1U : 0U;
				OSDCFlushRange(ioctl->IoBuffer, sizeof(u32));
			}
			return up ? 1 : 0;
		}

		case IOCTL_USBETH_SHUTDOWN:
		{
			if (state->UsbFd >= 0)
			{
				OSCloseFD(state->UsbFd);
				state->UsbFd = -1;
			}
			state->Initialized = false;
			state->LinkUp = false;
			return IPC_SUCCESS;
		}

		default:
			return IPC_EINVAL;
	}
}

static s32 HandleIoctlv(UsbEthState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != USBETH_FD_HANDLE)
		return IPC_EINVAL;
	if (!state->Initialized || state->UsbFd < 0)
		return IPC_NOTREADY;

	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	const IoctlvMessageData* vec = ioctlv->MessageData;

	switch (ioctlv->Ioctl)
	{
		case IOCTLV_USBETH_SEND_FRAME:
		{
			if (ioctlv->InputArgc < 1 || vec[0].Data == NULL || vec[0].Length == 0 ||
			    vec[0].Length > USBETH_MAX_FRAME_SIZE)
				return IPC_EINVAL;

			u16 len = (u16)vec[0].Length;
			u16 inv = (u16)~len;
			// AX88772 4-byte little-endian TX header: [len_lo, len_hi, ~len_lo, ~len_hi]
			_usbEthFrameBuf[0] = (u8)(len & 0xFFU);
			_usbEthFrameBuf[1] = (u8)(len >> 8);
			_usbEthFrameBuf[2] = (u8)(inv & 0xFFU);
			_usbEthFrameBuf[3] = (u8)(inv >> 8);
			memcpy(_usbEthFrameBuf + 4U, vec[0].Data, len);

			s32 sent = AxBulk(state->UsbFd, AX_EP_BULK_OUT, _usbEthFrameBuf, (u16)(len + 4U));
			if (sent < 4)
				return IOS_EIO;
			state->TxCount++;
			return sent - 4;
		}

		case IOCTLV_USBETH_RECV_FRAME:
		{
			if (ioctlv->IoArgc < 1 || vec[0].Data == NULL || vec[0].Length == 0)
				return IPC_EINVAL;

			u16 maxRead = vec[0].Length < USBETH_MAX_FRAME_SIZE ? (u16)vec[0].Length : (u16)USBETH_MAX_FRAME_SIZE;
			s32 recvd = AxBulk(state->UsbFd, AX_EP_BULK_IN, _usbEthFrameBuf, (u16)(maxRead + 4U));
			if (recvd < 4)
				return IOS_EIO;

			u16 len = (u16)((u16)_usbEthFrameBuf[0] | ((u16)_usbEthFrameBuf[1] << 8));
			u16 inv = (u16)((u16)_usbEthFrameBuf[2] | ((u16)_usbEthFrameBuf[3] << 8));
			if ((u16)(len ^ inv) != 0xFFFFU || len > (u16)(recvd - 4) || len > vec[0].Length)
				return IOS_EIO;

			memcpy(vec[0].Data, _usbEthFrameBuf + 4U, len);
			OSDCFlushRange(vec[0].Data, len);
			state->RxCount++;
			return (s32)len;
		}

		default:
			return IPC_EINVAL;
	}
}

s32 UsbEthInit(UsbEthState* state, void** queueBuf, u32 queueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	state->UsbFd = -1;

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSRegisterResourceManager(USBETH_DEVICE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void UsbEthProcessMessage(UsbEthState* state, IpcMessage* message)
{
	s32 result = IPC_EINVAL;
	switch (message->Request.Command)
	{
		case IOS_OPEN:
			result = HandleOpen(&message->Request);
			break;
		case IOS_CLOSE:
			result = HandleClose(&message->Request);
			break;
		case IOS_IOCTL:
			result = HandleIoctl(state, &message->Request);
			break;
		case IOS_IOCTLV:
			result = HandleIoctlv(state, &message->Request);
			break;
		default:
			result = IPC_EINVAL;
			break;
	}
	OSResourceReply(message, result);
}

#ifndef USBETH_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: ETH: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = UsbEthInit(&_usbEthState, _usbEthQueueBuffer, sizeof(_usbEthQueueBuffer) / sizeof(_usbEthQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		IpcMessage* message = NULL;
		ret = OSReceiveMessage(_usbEthState.QueueId, &message, 0);
		if (ret < 0 || message == NULL)
			continue;

		UsbEthProcessMessage(&_usbEthState, message);
	}

	return 0;
}
#endif
