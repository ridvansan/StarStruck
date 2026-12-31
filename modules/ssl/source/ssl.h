/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ssl - SSL/TLS Resource Manager (/dev/net/ssl) internals

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>
#include <ios/ssl.h>

#define SSL_FD_HANDLE      1
#define SSL_RECORD_HDR_LEN 5U
#define SSL_MAC_LEN        20U
#define SSL_AES_BLOCK_LEN  16U

typedef struct
{
	bool InUse;
	bool Connected;
	bool HandshakeDone;
	s32 SocketFd;
	u32 VerifyOptions;
	bool HasRootCa;
	u32 BuiltinRootCaId;
	u32 RootCaLength;
	bool HasClientCert;
	u32 BuiltinClientCertId;
	u32 ClientCertLength;
	u16 ActiveCipherSuite;
	u8 ClientRandom[32];
	u8 ServerRandom[32];
	// Starlet IOSC key handles & TLS 1.0 CBC IV / sequence state
	u32 ClientWriteKeyHandle;
	u32 ServerWriteKeyHandle;
	u32 ClientMacKeyHandle;
	u32 ServerMacKeyHandle;
	u8 ClientWriteIv[SSL_AES_BLOCK_LEN] ALIGNED(16);
	u8 ServerWriteIv[SSL_AES_BLOCK_LEN] ALIGNED(16);
	u64 WriteSeqNum;
	u64 ReadSeqNum;
	char Hostname[SSL_MAX_HOSTNAME_LEN];
} SslContext;

typedef struct
{
	s32 QueueId;
	SslContext Contexts[SSL_MAX_CONTEXTS];
} SslState;

s32 SslInit(SslState* state, void** queueBuf, u32 queueLen);
void SslProcessMessage(SslState* state, IpcMessage* message);
