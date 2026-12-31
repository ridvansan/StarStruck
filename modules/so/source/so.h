/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	so - Network Socket Manager (/dev/net/ip/top) internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>
#include <ios/so.h>

#define SO_FD_HANDLE      1
#define SO_MAX_SOCKETS    16U
#define SO_RING_CAPACITY  2048U
#define SO_DEFAULT_HOSTID 0x7F000001U // 127.0.0.1

typedef struct
{
	bool InUse;
	u32 Family;
	u32 Type;
	u32 Protocol;
	u32 Flags;
	bool Bound;
	bool Listening;
	bool Connected;
	bool ShutRd;
	bool ShutWr;
	bool ReuseAddr;
	SoSockAddrIn LocalAddr;
	SoSockAddrIn PeerAddr;
	s32 PeerSock;        // Loopback connected peer socket index, or -1
	s32 PendingAccept;   // Loopback pending incoming socket index, or -1
	u32 SendBufSize;
	u32 RecvBufSize;
	s32 LastError;
	// Circular receive buffer (for both TCP stream and UDP loopback payloads)
	u32 RxHead;
	u32 RxTail;
	u32 RxCount;
	SoSockAddrIn LastDatagramFrom;
	u8 RxBuffer[SO_RING_CAPACITY];
} SoSocket;

typedef struct
{
	s32 QueueId;
	bool Started;
	u32 HostId;
	u32 Netmask;
	u32 Gateway;
	u32 PrimaryDns;
	u32 SecondaryDns;
	u32 LinkState;
	u8 MacAddr[6];
	u16 NextEphemeralPort;
	s32 GlobalLastError;
	SoSocket Sockets[SO_MAX_SOCKETS];
} SoState;

s32 SoInit(SoState* state, void** queueBuf, u32 queueLen);
void SoProcessMessage(SoState* state, IpcMessage* message);
