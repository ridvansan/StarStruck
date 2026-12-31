/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ssl_test - unit tests for SSL (/dev/net/ssl)

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/so.h>
#include <ios/ssl.h>
#include <ios/syscalls.h>
#include <string.h>

#include "runtime/test.h"
#include "ssl.h"

// ---- Mock /dev/net/ip/top TLS peer & IOSC PRNG ----

static u8 MockLastSent[256];
static u32 MockLastSentLen;
static u8 MockNextRecv[256];
static u32 MockNextRecvLen;
static bool MockRecvQueueEmpty;

static s32 LastReplyResult;
static u32 ReplyCount;
static s32 NextQueueId;

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, SSL_DEVICE_PATH) == 0);
	return IPC_SUCCESS;
}

s32 OSResourceReply(IpcMessage* message UNUSED, s32 requestReturnValue)
{
	LastReplyResult = requestReturnValue;
	ReplyCount++;
	return IPC_SUCCESS;
}

void OSDCFlushRange(const void* start UNUSED, u32 size UNUSED)
{
}

s32 OSIOSCGenerateRandom(void* data, u32 size)
{
	u8* p = (u8*)data;
	for (u32 i = 0; i < size; i++)
		p[i] = (u8)(0x40 + i);
	return IPC_SUCCESS;
}

s32 OSOpenFD(const char* path, int mode UNUSED)
{
	if (strcmp(path, SO_DEVICE_PATH) == 0)
		return 50;
	return IPC_ENOENT;
}

s32 OSCloseFD(s32 fd UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSIoctlvFD(s32 fd, u32 requestId, u32 inCount UNUSED, u32 ioCount UNUSED, IoctlvMessageData* vecs)
{
	if (fd != 50)
		return IPC_EINVAL;

	if (requestId == IOCTLV_SO_SENDTO)
	{
		u32 len = vecs[0].Length < sizeof(MockLastSent) ? vecs[0].Length : sizeof(MockLastSent);
		memcpy(MockLastSent, vecs[0].Data, len);
		MockLastSentLen = len;
		return (s32)vecs[0].Length;
	}

	if (requestId == IOCTLV_SO_RECVFROM)
	{
		if (MockRecvQueueEmpty)
			return SO_EWOULDBLOCK;
		u32 len = MockNextRecvLen < vecs[1].Length ? MockNextRecvLen : vecs[1].Length;
		memcpy(vecs[1].Data, MockNextRecv, len);
		return (s32)len;
	}

	return IPC_EINVAL;
}

// ---- Helpers ----

static SslState State;
static void* QueueBuf[16];

static void ResetEnv(void)
{
	memset(MockLastSent, 0, sizeof(MockLastSent));
	MockLastSentLen = 0;
	memset(MockNextRecv, 0, sizeof(MockNextRecv));
	MockNextRecvLen = 0;
	MockRecvQueueEmpty = false;
	LastReplyResult = 0;
	ReplyCount = 0;
	NextQueueId = 0;
	CHECK_EQUAL(SslInit(&State, QueueBuf, 16), IPC_SUCCESS);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	SslProcessMessage(&State, &msg);
	return LastReplyResult;
}

static s32 SendSslIoctlv(u32 ioctl, u32 inCount, u32 ioCount, IoctlvMessageData* vecs)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = SSL_FD_HANDLE;
	msg.Request.Message.Ioctlv.Ioctl = ioctl;
	msg.Request.Message.Ioctlv.InputArgc = inCount;
	msg.Request.Message.Ioctlv.IoArgc = ioCount;
	msg.Request.Message.Ioctlv.MessageData = vecs;
	SslProcessMessage(&State, &msg);
	return LastReplyResult;
}

// ---- Tests ----

static void TestContextLimitAndCertOptions(void)
{
	ResetEnv();
	CHECK_EQUAL(SendOpen(SSL_DEVICE_PATH), SSL_FD_HANDLE);
	CHECK_EQUAL(SendOpen("/dev/net/bad"), IPC_ENOENT);

	u32 outBuf[8] ALIGNED(32);
	u32 optBuf[8] ALIGNED(32) = { SSL_VERIFY_ALL };
	char host[32] ALIGNED(32) = "nus.cdn.shop.wii.com";

	// Allocate all 4 contexts
	for (u32 i = 0; i < SSL_MAX_CONTEXTS; i++)
	{
		IoctlvMessageData vecs[3] = { { outBuf, 32 }, { optBuf, 32 }, { host, sizeof(host) } };
		CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_NEW, 1, 2, vecs), IPC_SUCCESS);
		CHECK_EQUAL((s32)outBuf[0], (s32)i);
	}

	// 5th context fails with SSL_ERR_MAX
	IoctlvMessageData vecs[3] = { { outBuf, 32 }, { optBuf, 32 }, { host, sizeof(host) } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_NEW, 1, 2, vecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_ERR_MAX);

	// Set builtin Root CA & client cert on context 0
	u32 ctx0[8] ALIGNED(32) = { 0 };
	u32 caId[8] ALIGNED(32) = { 2 };
	IoctlvMessageData caVecs[3] = { { outBuf, 32 }, { ctx0, 32 }, { caId, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_SETBUILTINROOTCA, 1, 2, caVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);
	CHECK(State.Contexts[0].HasRootCa);
	CHECK_EQUAL(State.Contexts[0].BuiltinRootCaId, 2U);

	u8 certDer[16] ALIGNED(32) = { 0x30, 0x82 };
	u8 keyDer[16] ALIGNED(32) = { 0x30, 0x82 };
	IoctlvMessageData ccVecs[4] = { { outBuf, 32 }, { ctx0, 32 }, { certDer, sizeof(certDer) }, { keyDer, sizeof(keyDer) } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_SETCLIENTCERT, 1, 3, ccVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);
	CHECK(State.Contexts[0].HasClientCert);

	IoctlvMessageData unsetVecs[2] = { { outBuf, 32 }, { ctx0, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_UNSETCLIENTCERT, 1, 1, unsetVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);
	CHECK(!State.Contexts[0].HasClientCert);
}

static void TestHandshakeReadWriteAndShutdown(void)
{
	ResetEnv();
	u32 outBuf[8] ALIGNED(32);
	u32 optBuf[8] ALIGNED(32) = { SSL_VERIFY_ROOT_CA };
	char host[32] ALIGNED(32) = "shop.wii.com";

	IoctlvMessageData newVecs[3] = { { outBuf, 32 }, { optBuf, 32 }, { host, sizeof(host) } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_NEW, 1, 2, newVecs), IPC_SUCCESS);
	u32 ctxBuf[8] ALIGNED(32) = { outBuf[0] };

	// Connect to socket fd 3
	u32 sockBuf[8] ALIGNED(32) = { 3 };
	IoctlvMessageData connVecs[3] = { { outBuf, 32 }, { ctxBuf, 32 }, { sockBuf, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_CONNECT, 1, 2, connVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);

	// Handshake without Root CA fails with SSL_ERR_VROOTCA
	IoctlvMessageData hsVecs[2] = { { outBuf, 32 }, { ctxBuf, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_HANDSHAKE, 1, 1, hsVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_ERR_VROOTCA);

	// Set custom Root CA and prepare mock ServerHello record
	u8 rootDer[32] ALIGNED(32);
	memset(rootDer, 0x30, sizeof(rootDer));
	IoctlvMessageData rootVecs[3] = { { outBuf, 32 }, { ctxBuf, 32 }, { rootDer, sizeof(rootDer) } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_SETROOTCA, 1, 2, rootVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);

	memset(MockNextRecv, 0, sizeof(MockNextRecv));
	MockNextRecv[0] = TLS_REC_HANDSHAKE;
	MockNextRecv[1] = 0x03;
	MockNextRecv[2] = 0x01;
	MockNextRecv[3] = 0x00;
	MockNextRecv[4] = 42;
	MockNextRecv[5] = TLS_HS_SERVER_HELLO;
	memset(MockNextRecv + 11, 0xBB, 32); // ServerRandom
	MockNextRecvLen = SSL_RECORD_HDR_LEN + 42;

	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_HANDSHAKE, 1, 1, hsVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);
	CHECK_EQUAL(MockLastSent[0], TLS_REC_HANDSHAKE);
	CHECK_EQUAL(MockLastSent[5], TLS_HS_CLIENT_HELLO);
	CHECK_EQUAL(MockLastSent[11], 0x40U); // IOSC PRNG first byte!

	// Cipher info returns TLS_RSA_WITH_AES_128_SHA
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_GETCIPHERINFO, 1, 1, hsVecs), IPC_SUCCESS);
	CHECK_EQUAL((u32)outBuf[0], TLS_CIPHER_RSA_AES128_SHA);

	// SSL_WRITE sends TLS application_data record
	const char req[] = "GET / HTTP/1.0\r\n\r\n";
	IoctlvMessageData wrVecs[3] = { { outBuf, 32 }, { ctxBuf, 32 }, { (void*)req, sizeof(req) - 1 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_WRITE, 1, 2, wrVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], (s32)(sizeof(req) - 1));
	CHECK_EQUAL(MockLastSent[0], TLS_REC_APPLICATION_DATA);
	CHECK_BYTES(MockLastSent + SSL_RECORD_HDR_LEN, req, sizeof(req) - 1);

	// SSL_READ unpacks TLS application_data record
	const char reply[] = "HTTP/1.0 200 OK";
	MockNextRecv[0] = TLS_REC_APPLICATION_DATA;
	MockNextRecv[1] = 0x03;
	MockNextRecv[2] = 0x01;
	MockNextRecv[3] = 0x00;
	MockNextRecv[4] = (u8)(sizeof(reply) - 1);
	memcpy(MockNextRecv + SSL_RECORD_HDR_LEN, reply, sizeof(reply) - 1);
	MockNextRecvLen = SSL_RECORD_HDR_LEN + (sizeof(reply) - 1);

	char readBuf[32] ALIGNED(32);
	memset(readBuf, 0, sizeof(readBuf));
	IoctlvMessageData rdVecs[3] = { { outBuf, 32 }, { readBuf, sizeof(readBuf) }, { ctxBuf, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_READ, 2, 1, rdVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], (s32)(sizeof(reply) - 1));
	CHECK_BYTES(readBuf, reply, sizeof(reply) - 1);

	// SSL_SHUTDOWN sends TLS close_notify alert & frees context
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_SHUTDOWN, 1, 1, hsVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);
	CHECK_EQUAL(MockLastSent[0], TLS_REC_ALERT);
	CHECK(!State.Contexts[0].InUse);
}

int main(void)
{
	TestContextLimitAndCertOptions();
	TestHandshakeReadWriteAndShutdown();
	return TestFinish("ssl");
}
