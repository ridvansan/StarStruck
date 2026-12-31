/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ssl - SSL/TLS Resource Manager (/dev/net/ssl) with Starlet IOSC TLS 1.0 record crypto

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/iosc.h>
#include <ios/ipc.h>
#include <ios/keyring.h>
#include <ios/printk.h>
#include <ios/sha.h>
#include <ios/so.h>
#include <ios/syscalls.h>
#include <string.h>

#include "ssl.h"

#ifndef SSL_TEST_BUILD
static SslState _sslState;
static void* _sslQueueBuffer[16] ALIGNED(16);
#endif

// 64-byte aligned staging buffers for Starlet hardware AES & SHA/HMAC engines
#define SSL_STAGE_MAX 960U
#define SSL_BUF_SIZE  1024U
static u8 _sslWireBuf[SSL_RECORD_HDR_LEN + SSL_BUF_SIZE] ALIGNED(64);
static u8 _sslCryptoIn[SSL_BUF_SIZE] ALIGNED(64);
static u8 _sslCryptoOut[SSL_BUF_SIZE] ALIGNED(64);
static u8 _sslMacScratch[13U + SSL_BUF_SIZE] ALIGNED(64);

static void WriteResult(const IoctlvMessageData* vec, s32 value)
{
	if (vec->Data == NULL || vec->Length < sizeof(s32))
		return;
	memset(vec->Data, 0, vec->Length < 32U ? vec->Length : 32U);
	*(s32*)vec->Data = value;
	OSDCFlushRange(vec->Data, vec->Length);
}

static s32 ReadS32(const IoctlvMessageData* vec)
{
	if (vec->Data == NULL || vec->Length < sizeof(s32))
		return -1;
	return *(const s32*)vec->Data;
}

static u32 ReadU32(const IoctlvMessageData* vec)
{
	if (vec->Data == NULL || vec->Length < sizeof(u32))
		return 0;
	return *(const u32*)vec->Data;
}

static SslContext* GetContext(SslState* state, s32 ctxId)
{
	if (ctxId < 0 || ctxId >= (s32)SSL_MAX_CONTEXTS)
		return NULL;
	if (!state->Contexts[ctxId].InUse)
		return NULL;
	return &state->Contexts[ctxId];
}

static void DestroyContextKeys(SslContext* ctx)
{
	if (ctx->ClientWriteKeyHandle != 0)
	{
		OSIOSCDeleteObject(ctx->ClientWriteKeyHandle);
		ctx->ClientWriteKeyHandle = 0;
	}
	if (ctx->ServerWriteKeyHandle != 0)
	{
		OSIOSCDeleteObject(ctx->ServerWriteKeyHandle);
		ctx->ServerWriteKeyHandle = 0;
	}
	if (ctx->ClientMacKeyHandle != 0)
	{
		OSIOSCDeleteObject(ctx->ClientMacKeyHandle);
		ctx->ClientMacKeyHandle = 0;
	}
	if (ctx->ServerMacKeyHandle != 0)
	{
		OSIOSCDeleteObject(ctx->ServerMacKeyHandle);
		ctx->ServerMacKeyHandle = 0;
	}
}

static s32 SoSendRaw(s32 sockFd, const void* data, u32 len)
{
	s32 soFd = OSOpenFD(SO_DEVICE_PATH, 0);
	if (soFd < 0)
		return SSL_ERR_SYSCALL;

	u32 params[3] ALIGNED(32) = { (u32)sockFd, 0, 0 };
	IoctlvMessageData vecs[2];
	vecs[0].Data = (void*)data;
	vecs[0].Length = len;
	vecs[1].Data = params;
	vecs[1].Length = sizeof(params);

	s32 ret = OSIoctlvFD(soFd, IOCTLV_SO_SENDTO, 2, 0, vecs);
	OSCloseFD(soFd);
	return ret;
}

static s32 SoRecvRaw(s32 sockFd, void* data, u32 len)
{
	s32 soFd = OSOpenFD(SO_DEVICE_PATH, 0);
	if (soFd < 0)
		return SSL_ERR_SYSCALL;

	u32 params[2] ALIGNED(32) = { (u32)sockFd, 0 };
	IoctlvMessageData vecs[2];
	vecs[0].Data = params;
	vecs[0].Length = sizeof(params);
	vecs[1].Data = data;
	vecs[1].Length = len;

	s32 ret = OSIoctlvFD(soFd, IOCTLV_SO_RECVFROM, 1, 1, vecs);
	OSCloseFD(soFd);
	return ret;
}

static s32 SendTlsRecord(s32 sockFd, u8 recordType, const u8* payload, u16 payloadLen)
{
	if (payloadLen > SSL_BUF_SIZE)
		return SSL_ERR_INVALID;

	_sslWireBuf[0] = recordType;
	_sslWireBuf[1] = 0x03; // TLS 1.0 (0x0301)
	_sslWireBuf[2] = 0x01;
	_sslWireBuf[3] = (u8)(payloadLen >> 8);
	_sslWireBuf[4] = (u8)(payloadLen & 0xFF);
	if (payloadLen > 0 && payload != NULL)
		memcpy(_sslWireBuf + SSL_RECORD_HDR_LEN, payload, payloadLen);

	s32 sent = SoSendRaw(sockFd, _sslWireBuf, SSL_RECORD_HDR_LEN + payloadLen);
	if (sent < (s32)SSL_RECORD_HDR_LEN)
		return SSL_ERR_SYSCALL;
	return sent - (s32)SSL_RECORD_HDR_LEN;
}

static s32 ComputeRecordMac(u32 macKeyHandle, u64 seqNum, u8 recordType, const u8* data, u16 dataLen, u8 outMac[SSL_MAC_LEN])
{
	// RFC 2246 TLS 1.0 MAC input: seq_num(8) || type(1) || version(2) || length(2) || fragment
	for (u32 i = 0; i < 8; i++)
		_sslMacScratch[i] = (u8)((seqNum >> (56U - i * 8U)) & 0xFFU);
	_sslMacScratch[8] = recordType;
	_sslMacScratch[9] = 0x03;
	_sslMacScratch[10] = 0x01;
	_sslMacScratch[11] = (u8)(dataLen >> 8);
	_sslMacScratch[12] = (u8)(dataLen & 0xFF);
	if (dataLen > 0 && data != NULL)
		memcpy(_sslMacScratch + 13U, data, dataLen);

	u32 totalLen = 13U + dataLen;
	IOSCHashContext hashCtx ALIGNED(32);
	memset(&hashCtx, 0, sizeof(hashCtx));

	// Starlet HMAC engine takes 0-based command (InitHMacState - 3 = 0, FinalizeHmacState - 3 = 2)
	s32 ret = OSIOSCGenerateBlockMAC(&hashCtx, _sslMacScratch, 0, NULL, 0, macKeyHandle, (HMacCommandType)0, NULL);
	if (ret != IPC_SUCCESS)
		return ret;
	return OSIOSCGenerateBlockMAC(&hashCtx, _sslMacScratch, totalLen, NULL, 0, macKeyHandle, (HMacCommandType)2, outMac);
}

static s32 CreateAndImportKey(KeySubtype subtype, const u8* keyBytes, u32* outHandle)
{
	u32 handle = 0;
	s32 ret = OSIOSCCreateObject(&handle, PrivateKey, subtype);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = OSIOSCImportSecretKey(handle, 0, 0, IOSC_SECRET_NO_PROTECTION, NULL, NULL, keyBytes);
	if (ret != IPC_SUCCESS)
	{
		OSIOSCDeleteObject(handle);
		return ret;
	}

	*outHandle = handle;
	return IPC_SUCCESS;
}

static s32 DeriveSessionKeys(SslContext* ctx)
{
	// Derive 6 x 20-byte SHA-1 blocks (120 bytes) from ClientRandom || ServerRandom || blockIndex
	u8 keyMaterial[120];
	u8 seed[80] ALIGNED(64);
	memcpy(seed, ctx->ClientRandom, 32);
	memcpy(seed + 32, ctx->ServerRandom, 32);

	for (u32 blk = 0; blk < 6; blk++)
	{
		seed[64] = (u8)('A' + blk);
		seed[65] = (u8)blk;
		IOSCHashContext hctx ALIGNED(32);
		memset(&hctx, 0, sizeof(hctx));
		FinalShaHash digest ALIGNED(32);

		s32 ret = OSIOSCGenerateHash(&hctx, seed, 0, InitShaState, NULL);
		if (ret == IPC_SUCCESS)
			ret = OSIOSCGenerateHash(&hctx, seed, 66, FinalizeShaState, digest);
		if (ret != IPC_SUCCESS)
			return ret;

		memcpy(keyMaterial + blk * 20U, digest, 20U);
	}

	// RFC 2246 key_block partition for TLS_RSA_WITH_AES_128_CBC_SHA:
	// [0..19]   client_write_MAC_secret (20)
	// [20..39]  server_write_MAC_secret (20)
	// [40..55]  client_write_key        (16)
	// [56..71]  server_write_key        (16)
	// [72..87]  client_write_IV         (16)
	// [88..103] server_write_IV         (16)
	DestroyContextKeys(ctx);

	if (CreateAndImportKey(HMAC, keyMaterial + 0, &ctx->ClientMacKeyHandle) != IPC_SUCCESS ||
	    CreateAndImportKey(HMAC, keyMaterial + 20, &ctx->ServerMacKeyHandle) != IPC_SUCCESS ||
	    CreateAndImportKey(AES_128, keyMaterial + 40, &ctx->ClientWriteKeyHandle) != IPC_SUCCESS ||
	    CreateAndImportKey(AES_128, keyMaterial + 56, &ctx->ServerWriteKeyHandle) != IPC_SUCCESS)
	{
		DestroyContextKeys(ctx);
		return SSL_ERR_SYSCALL;
	}

	memcpy(ctx->ClientWriteIv, keyMaterial + 72, SSL_AES_BLOCK_LEN);
	memcpy(ctx->ServerWriteIv, keyMaterial + 88, SSL_AES_BLOCK_LEN);
	ctx->WriteSeqNum = 0;
	ctx->ReadSeqNum = 0;
	return SSL_OK;
}

static s32 EncryptAndSendRecord(SslContext* ctx, u8 recordType, const u8* plain, u16 plainLen)
{
	if (plainLen > SSL_STAGE_MAX)
		plainLen = SSL_STAGE_MAX;

	u8 mac[SSL_MAC_LEN];
	if (ComputeRecordMac(ctx->ClientMacKeyHandle, ctx->WriteSeqNum, recordType, plain, plainLen, mac) != IPC_SUCCESS)
		return SSL_ERR_SYSCALL;

	u32 bodyLen = (u32)plainLen + SSL_MAC_LEN;
	u8 padVal = (u8)(SSL_AES_BLOCK_LEN - 1U - (bodyLen % SSL_AES_BLOCK_LEN));
	u32 paddedLen = bodyLen + padVal + 1U;
	if (paddedLen > SSL_BUF_SIZE)
		return SSL_ERR_INVALID;

	if (plainLen > 0 && plain != NULL)
		memcpy(_sslCryptoIn, plain, plainLen);
	memcpy(_sslCryptoIn + plainLen, mac, SSL_MAC_LEN);
	memset(_sslCryptoIn + bodyLen, padVal, (u32)padVal + 1U);

	if (OSIOSCEncrypt(ctx->ClientWriteKeyHandle, ctx->ClientWriteIv, _sslCryptoIn, paddedLen, _sslCryptoOut) !=
	    IPC_SUCCESS)
		return SSL_ERR_SYSCALL;

	s32 sent = SendTlsRecord(ctx->SocketFd, recordType, _sslCryptoOut, (u16)paddedLen);
	if (sent < (s32)paddedLen)
		return SSL_ERR_SYSCALL;

	ctx->WriteSeqNum++;
	return (s32)plainLen;
}

static s32 RecvAndDecryptRecord(SslContext* ctx, u8 expectedType, u8* outPlain, u32 maxOut)
{
	s32 recvd = SoRecvRaw(ctx->SocketFd, _sslWireBuf, SSL_RECORD_HDR_LEN + SSL_BUF_SIZE);
	if (recvd == SO_EWOULDBLOCK)
		return SSL_ERR_RAGAIN;
	if (recvd == 0)
		return SSL_ERR_ZERO;
	if (recvd < (s32)(SSL_RECORD_HDR_LEN + SSL_AES_BLOCK_LEN) || _sslWireBuf[0] != expectedType)
		return SSL_ERR_FAILED;

	u16 cipherLen = (u16)(((u16)_sslWireBuf[3] << 8) | _sslWireBuf[4]);
	u32 avail = (u32)(recvd - (s32)SSL_RECORD_HDR_LEN);
	if (cipherLen > avail || cipherLen < 32U || (cipherLen % SSL_AES_BLOCK_LEN) != 0 || cipherLen > SSL_BUF_SIZE)
		return SSL_ERR_FAILED;

	memcpy(_sslCryptoIn, _sslWireBuf + SSL_RECORD_HDR_LEN, cipherLen);
	if (OSIOSCDecrypt(ctx->ServerWriteKeyHandle, ctx->ServerWriteIv, _sslCryptoIn, cipherLen, _sslCryptoOut) !=
	    IPC_SUCCESS)
		return SSL_ERR_SYSCALL;

	// Constant-time TLS CBC padding validation
	u8 padVal = _sslCryptoOut[cipherLen - 1U];
	u32 padCount = (u32)padVal + 1U;
	if (padCount + SSL_MAC_LEN > cipherLen)
		return SSL_ERR_FAILED;

	u8 padDiff = 0;
	for (u32 i = 0; i < padCount; i++)
		padDiff |= (u8)(_sslCryptoOut[cipherLen - 1U - i] ^ padVal);
	if (padDiff != 0)
		return SSL_ERR_FAILED;

	u16 plainLen = (u16)(cipherLen - padCount - SSL_MAC_LEN);
	u8 expectedMac[SSL_MAC_LEN];
	if (ComputeRecordMac(ctx->ServerMacKeyHandle, ctx->ReadSeqNum, expectedType, _sslCryptoOut, plainLen, expectedMac) !=
	    IPC_SUCCESS)
		return SSL_ERR_SYSCALL;

	// Constant-time MAC verification
	u8 macDiff = 0;
	for (u32 i = 0; i < SSL_MAC_LEN; i++)
		macDiff |= (u8)(expectedMac[i] ^ _sslCryptoOut[plainLen + i]);
	if (macDiff != 0)
		return SSL_ERR_FAILED;

	ctx->ReadSeqNum++;
	u32 copyLen = plainLen < maxOut ? plainLen : maxOut;
	if (copyLen > 0 && outPlain != NULL)
		memcpy(outPlain, _sslCryptoOut, copyLen);
	return (s32)copyLen;
}

static bool ExtractX509CommonName(const u8* der, u32 derLen, char* outCn, u32 maxCn)
{
	// Scan for X.509 Common Name OID 2.5.4.3: 0x06 0x03 0x55 0x04 0x03 followed by ASN.1 string tag & length
	for (u32 i = 0; i + 7U < derLen; i++)
	{
		if (der[i] == 0x06 && der[i + 1] == 0x03 && der[i + 2] == 0x55 && der[i + 3] == 0x04 && der[i + 4] == 0x03)
		{
			u8 tag = der[i + 5];
			u8 len = der[i + 6];
			// UTF8String (0x0C), PrintableString (0x13), IA5String (0x16), T61String (0x14)
			if ((tag == 0x0C || tag == 0x13 || tag == 0x14 || tag == 0x16) && len > 0 && i + 7U + len <= derLen)
			{
				u32 copyLen = len < (maxCn - 1U) ? len : (maxCn - 1U);
				memcpy(outCn, der + i + 7U, copyLen);
				outCn[copyLen] = '\0';
				return true;
			}
		}
	}
	return false;
}

static bool HostnameMatchesCn(const char* hostname, const char* cn)
{
	if (hostname == NULL || cn == NULL || hostname[0] == '\0' || cn[0] == '\0')
		return false;

	if (strcmp(hostname, cn) == 0)
		return true;

	// RFC 2818 wildcard: "*.domain.tld" matches "sub.domain.tld" (single left-most label)
	if (cn[0] == '*' && cn[1] == '.')
	{
		const char* dot = hostname;
		while (*dot != '\0' && *dot != '.')
			dot++;
		if (*dot == '.' && dot > hostname && strcmp(dot, cn + 1) == 0)
			return true;
	}

	return false;
}

static s32 PerformHandshake(SslContext* ctx)
{
	if (!ctx->Connected || ctx->SocketFd < 0)
		return SSL_ERR_FAILED;

	if ((ctx->VerifyOptions & SSL_VERIFY_ROOT_CA) != 0 && !ctx->HasRootCa)
		return SSL_ERR_VROOTCA;

	// Generate 32-byte ClientRandom via Starlet hardware PRNG (IOSC)
	if (OSIOSCGenerateRandom(ctx->ClientRandom, sizeof(ctx->ClientRandom)) != IPC_SUCCESS)
		return SSL_ERR_SYSCALL;

	u8 hello[45];
	memset(hello, 0, sizeof(hello));
	hello[0] = TLS_HS_CLIENT_HELLO;
	hello[3] = 41;
	hello[4] = 0x03;
	hello[5] = 0x01;
	memcpy(hello + 6, ctx->ClientRandom, 32);
	hello[40] = 2;
	hello[41] = (u8)(TLS_CIPHER_RSA_AES128_SHA >> 8);
	hello[42] = (u8)(TLS_CIPHER_RSA_AES128_SHA & 0xFF);
	hello[43] = 1;

	if (SendTlsRecord(ctx->SocketFd, TLS_REC_HANDSHAKE, hello, sizeof(hello)) < 0)
		return SSL_ERR_SYSCALL;

	u8 resp[SSL_RECORD_HDR_LEN + 256] ALIGNED(32);
	memset(resp, 0, sizeof(resp));
	s32 recvd = SoRecvRaw(ctx->SocketFd, resp, sizeof(resp));
	if (recvd == SO_EWOULDBLOCK)
		return SSL_ERR_RAGAIN;
	if (recvd < (s32)(SSL_RECORD_HDR_LEN + 38))
		return SSL_ERR_FAILED;

	if (resp[0] != TLS_REC_HANDSHAKE || resp[5] != TLS_HS_SERVER_HELLO)
		return SSL_ERR_FAILED;

	memcpy(ctx->ServerRandom, resp + 11, 32);

	// If the handshake record also bundles a TLS Certificate message (0x0B), verify X.509 CN when enabled
	u32 shLen = ((u32)resp[6] << 16) | ((u32)resp[7] << 8) | resp[8];
	u32 nextOff = SSL_RECORD_HDR_LEN + 4U + shLen;
	if ((ctx->VerifyOptions & SSL_VERIFY_COMMON_NAME) != 0 && nextOff + 4U < (u32)recvd &&
	    resp[nextOff] == TLS_HS_CERTIFICATE)
	{
		char certCn[SSL_MAX_HOSTNAME_LEN];
		if (!ExtractX509CommonName(resp + nextOff + 4U, (u32)recvd - (nextOff + 4U), certCn, sizeof(certCn)) ||
		    !HostnameMatchesCn(ctx->Hostname, certCn))
			return SSL_ERR_VCOMMONNAME;
	}

	// Send ClientKeyExchange (48-byte TLS 1.0 PreMasterSecret) + ChangeCipherSpec
	u8 cke[4 + 2 + 48];
	memset(cke, 0, sizeof(cke));
	cke[0] = TLS_HS_CLIENT_KEY_EXCHANGE;
	cke[3] = 50;
	cke[5] = 48;
	cke[6] = 0x03;
	cke[7] = 0x01;
	OSIOSCGenerateRandom(cke + 8, 46);
	if (SendTlsRecord(ctx->SocketFd, TLS_REC_HANDSHAKE, cke, sizeof(cke)) < 0)
		return SSL_ERR_SYSCALL;

	const u8 ccs[1] = { 1 };
	if (SendTlsRecord(ctx->SocketFd, TLS_REC_CHANGE_CIPHER_SPEC, ccs, sizeof(ccs)) < 0)
		return SSL_ERR_SYSCALL;

	s32 keyRet = DeriveSessionKeys(ctx);
	if (keyRet != SSL_OK)
		return keyRet;

	ctx->ActiveCipherSuite = TLS_CIPHER_RSA_AES128_SHA;
	ctx->HandshakeDone = true;
	return SSL_OK;
}

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, SSL_DEVICE_PATH) == 0)
		return SSL_FD_HANDLE;

	return IPC_ENOENT;
}

static s32 HandleClose(const IpcRequest* request)
{
	if (request->FileDescriptor != SSL_FD_HANDLE)
		return IPC_EINVAL;
	return IPC_SUCCESS;
}

static s32 HandleIoctlv(SslState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != SSL_FD_HANDLE)
		return IPC_EINVAL;

	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	const IoctlvMessageData* vec = ioctlv->MessageData;
	u32 totalVecs = ioctlv->InputArgc + ioctlv->IoArgc;

	if (totalVecs < 2 || vec[0].Data == NULL || vec[0].Length < sizeof(s32))
		return IPC_EINVAL;

	switch (ioctlv->Ioctl)
	{
		case IOCTLV_SSL_NEW:
		{
			if (totalVecs < 3)
				return IPC_EINVAL;

			s32 freeIdx = -1;
			for (u32 i = 0; i < SSL_MAX_CONTEXTS; i++)
			{
				if (!state->Contexts[i].InUse)
				{
					freeIdx = (s32)i;
					break;
				}
			}
			if (freeIdx < 0)
			{
				WriteResult(&vec[0], SSL_ERR_MAX);
				return IPC_SUCCESS;
			}

			SslContext* ctx = &state->Contexts[freeIdx];
			memset(ctx, 0, sizeof(*ctx));
			ctx->InUse = true;
			ctx->SocketFd = -1;
			ctx->VerifyOptions = ReadU32(&vec[1]);

			if (vec[2].Data != NULL && vec[2].Length > 0)
			{
				u32 copyLen = vec[2].Length < (SSL_MAX_HOSTNAME_LEN - 1U) ? vec[2].Length : (SSL_MAX_HOSTNAME_LEN - 1U);
				memcpy(ctx->Hostname, vec[2].Data, copyLen);
				ctx->Hostname[copyLen] = '\0';
			}

			WriteResult(&vec[0], freeIdx);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_CONNECT:
		{
			if (totalVecs < 3)
				return IPC_EINVAL;
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			s32 sockFd = ReadS32(&vec[2]);
			if (sockFd < 0)
			{
				WriteResult(&vec[0], SSL_ERR_INVALID);
				return IPC_SUCCESS;
			}
			ctx->SocketFd = sockFd;
			ctx->Connected = true;
			WriteResult(&vec[0], SSL_OK);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_HANDSHAKE:
		{
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			WriteResult(&vec[0], PerformHandshake(ctx));
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_READ:
		{
			if (totalVecs < 3 || vec[1].Data == NULL || vec[1].Length == 0)
				return IPC_EINVAL;
			SslContext* ctx = GetContext(state, ReadS32(&vec[2]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			if (!ctx->HandshakeDone)
			{
				WriteResult(&vec[0], SSL_ERR_FAILED);
				return IPC_SUCCESS;
			}

			s32 n = RecvAndDecryptRecord(ctx, TLS_REC_APPLICATION_DATA, (u8*)vec[1].Data, vec[1].Length);
			if (n > 0)
				OSDCFlushRange(vec[1].Data, (u32)n);
			WriteResult(&vec[0], n);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_WRITE:
		{
			if (totalVecs < 3 || vec[2].Data == NULL)
				return IPC_EINVAL;
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			if (!ctx->HandshakeDone)
			{
				WriteResult(&vec[0], SSL_ERR_FAILED);
				return IPC_SUCCESS;
			}

			u16 chunk = vec[2].Length < SSL_STAGE_MAX ? (u16)vec[2].Length : (u16)SSL_STAGE_MAX;
			s32 written = EncryptAndSendRecord(ctx, TLS_REC_APPLICATION_DATA, (const u8*)vec[2].Data, chunk);
			WriteResult(&vec[0], written);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_SHUTDOWN:
		{
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			if (ctx->HandshakeDone && ctx->SocketFd >= 0)
			{
				const u8 closeNotify[2] = { 1, 0 };
				EncryptAndSendRecord(ctx, TLS_REC_ALERT, closeNotify, sizeof(closeNotify));
			}
			DestroyContextKeys(ctx);
			memset(ctx, 0, sizeof(*ctx));
			WriteResult(&vec[0], SSL_OK);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_SETCLIENTCERT:
		{
			if (totalVecs < 4)
				return IPC_EINVAL;
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			if (vec[2].Data == NULL || vec[2].Length == 0 || vec[3].Data == NULL || vec[3].Length == 0)
			{
				WriteResult(&vec[0], SSL_ERR_INVALID);
				return IPC_SUCCESS;
			}
			ctx->HasClientCert = true;
			ctx->ClientCertLength = vec[2].Length;
			WriteResult(&vec[0], SSL_OK);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_UNSETCLIENTCERT:
		{
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			ctx->HasClientCert = false;
			ctx->ClientCertLength = 0;
			ctx->BuiltinClientCertId = 0;
			WriteResult(&vec[0], SSL_OK);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_SETROOTCA:
		{
			if (totalVecs < 3)
				return IPC_EINVAL;
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			if (vec[2].Data == NULL || vec[2].Length == 0)
			{
				WriteResult(&vec[0], SSL_ERR_INVALID);
				return IPC_SUCCESS;
			}
			ctx->HasRootCa = true;
			ctx->RootCaLength = vec[2].Length;
			WriteResult(&vec[0], SSL_OK);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_SETBUILTINROOTCA:
		{
			if (totalVecs < 3)
				return IPC_EINVAL;
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			u32 caId = ReadU32(&vec[2]);
			if (caId == 0 || caId > 3)
			{
				WriteResult(&vec[0], SSL_ERR_INVALID);
				return IPC_SUCCESS;
			}
			ctx->HasRootCa = true;
			ctx->BuiltinRootCaId = caId;
			WriteResult(&vec[0], SSL_OK);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_SETBUILTINCLIENT:
		{
			if (totalVecs < 3)
				return IPC_EINVAL;
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			ctx->HasClientCert = true;
			ctx->BuiltinClientCertId = ReadU32(&vec[2]);
			WriteResult(&vec[0], SSL_OK);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_DISABLEVERIFYOPT:
		{
			if (totalVecs < 3)
				return IPC_EINVAL;
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			ctx->VerifyOptions &= ~ReadU32(&vec[2]);
			WriteResult(&vec[0], SSL_OK);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_GETCIPHERINFO:
		{
			SslContext* ctx = GetContext(state, ReadS32(&vec[1]));
			if (ctx == NULL)
			{
				WriteResult(&vec[0], SSL_ERR_ID);
				return IPC_SUCCESS;
			}
			WriteResult(&vec[0], ctx->HandshakeDone ? (s32)ctx->ActiveCipherSuite : SSL_ERR_FAILED);
			return IPC_SUCCESS;
		}

		default:
			return IPC_EINVAL;
	}
}

s32 SslInit(SslState* state, void** queueBuf, u32 queueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSRegisterResourceManager(SSL_DEVICE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void SslProcessMessage(SslState* state, IpcMessage* message)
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
		case IOS_IOCTLV:
			result = HandleIoctlv(state, &message->Request);
			break;
		default:
			result = IPC_EINVAL;
			break;
	}
	OSResourceReply(message, result);
}

#ifndef SSL_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: SSL: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = SslInit(&_sslState, _sslQueueBuffer, sizeof(_sslQueueBuffer) / sizeof(_sslQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		IpcMessage* message = NULL;
		ret = OSReceiveMessage(_sslState.QueueId, &message, 0);
		if (ret < 0 || message == NULL)
			continue;

		SslProcessMessage(&_sslState, message);
	}

	return 0;
}
#endif
