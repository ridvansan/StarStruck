/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ssl - SSL/TLS Resource Manager (/dev/net/ssl)

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/printk.h>
#include <ios/so.h>
#include <ios/syscalls.h>
#include <string.h>

#include "ssl.h"

#ifndef SSL_TEST_BUILD
static SslState _sslState;
static void* _sslQueueBuffer[16] ALIGNED(16);
#endif

// Shared aligned record staging buffer (fits 1 KiB TLS records cleanly)
#define SSL_STAGE_MAX 1024U
static u8 _sslRecordBuf[SSL_RECORD_HDR_LEN + SSL_STAGE_MAX] ALIGNED(32);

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
	if (payloadLen > SSL_STAGE_MAX)
		payloadLen = SSL_STAGE_MAX;

	_sslRecordBuf[0] = recordType;
	_sslRecordBuf[1] = 0x03; // TLS 1.0 (0x0301)
	_sslRecordBuf[2] = 0x01;
	_sslRecordBuf[3] = (u8)(payloadLen >> 8);
	_sslRecordBuf[4] = (u8)(payloadLen & 0xFF);
	if (payloadLen > 0 && payload != NULL)
		memcpy(_sslRecordBuf + SSL_RECORD_HDR_LEN, payload, payloadLen);

	s32 sent = SoSendRaw(sockFd, _sslRecordBuf, SSL_RECORD_HDR_LEN + payloadLen);
	if (sent < (s32)SSL_RECORD_HDR_LEN)
		return SSL_ERR_SYSCALL;
	return sent - (s32)SSL_RECORD_HDR_LEN;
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

	// Build minimal TLS 1.0 ClientHello handshake message (45 bytes):
	// [0]=0x01 (ClientHello), [1..3]=len(41), [4..5]=0x0301, [6..37]=ClientRandom(32),
	// [38]=sessIdLen(0), [39..40]=cipherLen(2), [41..42]=0x002F (RSA_AES128_SHA), [43]=compLen(1), [44]=0x00
	u8 hello[45];
	memset(hello, 0, sizeof(hello));
	hello[0] = TLS_HS_CLIENT_HELLO;
	hello[1] = 0x00;
	hello[2] = 0x00;
	hello[3] = 41;
	hello[4] = 0x03;
	hello[5] = 0x01;
	memcpy(hello + 6, ctx->ClientRandom, 32);
	hello[38] = 0; // session_id length
	hello[39] = 0;
	hello[40] = 2; // cipher suites length
	hello[41] = (u8)(TLS_CIPHER_RSA_AES128_SHA >> 8);
	hello[42] = (u8)(TLS_CIPHER_RSA_AES128_SHA & 0xFF);
	hello[43] = 1; // compression methods length
	hello[44] = 0; // null compression

	if (SendTlsRecord(ctx->SocketFd, TLS_REC_HANDSHAKE, hello, sizeof(hello)) < 0)
		return SSL_ERR_SYSCALL;

	// Receive ServerHello record
	u8 resp[SSL_RECORD_HDR_LEN + 64] ALIGNED(32);
	memset(resp, 0, sizeof(resp));
	s32 recvd = SoRecvRaw(ctx->SocketFd, resp, sizeof(resp));
	if (recvd == SO_EWOULDBLOCK)
		return SSL_ERR_RAGAIN;
	if (recvd < (s32)(SSL_RECORD_HDR_LEN + 38))
		return SSL_ERR_FAILED;

	if (resp[0] != TLS_REC_HANDSHAKE || resp[5] != TLS_HS_SERVER_HELLO)
		return SSL_ERR_FAILED;

	memcpy(ctx->ServerRandom, resp + 11, 32);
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
			// Wii SSL_READ vector order: vec[0]=retval, vec[1]=readBuf, vec[2]=ctxId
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

			u32 maxPayload = vec[1].Length < SSL_STAGE_MAX ? vec[1].Length : SSL_STAGE_MAX;
			s32 recvd = SoRecvRaw(ctx->SocketFd, _sslRecordBuf, SSL_RECORD_HDR_LEN + maxPayload);
			if (recvd == SO_EWOULDBLOCK)
			{
				WriteResult(&vec[0], SSL_ERR_RAGAIN);
				return IPC_SUCCESS;
			}
			if (recvd == 0)
			{
				WriteResult(&vec[0], SSL_ERR_ZERO);
				return IPC_SUCCESS;
			}
			if (recvd < (s32)SSL_RECORD_HDR_LEN || _sslRecordBuf[0] != TLS_REC_APPLICATION_DATA)
			{
				WriteResult(&vec[0], SSL_ERR_FAILED);
				return IPC_SUCCESS;
			}

			u16 recLen = (u16)(((u16)_sslRecordBuf[3] << 8) | _sslRecordBuf[4]);
			u32 avail = (u32)(recvd - (s32)SSL_RECORD_HDR_LEN);
			u32 copyLen = recLen < avail ? recLen : avail;
			if (copyLen > vec[1].Length)
				copyLen = vec[1].Length;
			memcpy(vec[1].Data, _sslRecordBuf + SSL_RECORD_HDR_LEN, copyLen);
			OSDCFlushRange(vec[1].Data, copyLen);
			WriteResult(&vec[0], (s32)copyLen);
			return IPC_SUCCESS;
		}

		case IOCTLV_SSL_WRITE:
		{
			// Wii SSL_WRITE vector order: vec[0]=retval, vec[1]=ctxId, vec[2]=writeBuf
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
			s32 written = SendTlsRecord(ctx->SocketFd, TLS_REC_APPLICATION_DATA, (const u8*)vec[2].Data, chunk);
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
				const u8 closeNotify[2] = { 1, 0 }; // Warning, close_notify
				SendTlsRecord(ctx->SocketFd, TLS_REC_ALERT, closeNotify, sizeof(closeNotify));
			}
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
