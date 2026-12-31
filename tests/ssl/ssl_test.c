/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ssl_test - unit tests for SSL (/dev/net/ssl) with TLS 1.0 AES-CBC + HMAC-SHA1 record crypto

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/iosc.h>
#include <ios/ipc.h>
#include <ios/keyring.h>
#include <ios/sha.h>
#include <ios/so.h>
#include <ios/ssl.h>
#include <ios/syscalls.h>
#include <string.h>

#include "runtime/test.h"
#include "ssl.h"

// ---- Mock IOSC (AES-CBC + HMAC-SHA1 + SHA1 + Keyring) & /dev/net/ip/top ----

#define MOCK_MAX_KEYS 16U
typedef struct
{
	bool Used;
	u32 Subtype;
	u8 Bytes[20];
} MockKey;

static MockKey MockKeys[MOCK_MAX_KEYS];
static u32 MockDeletedKeyCount;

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

s32 OSIOSCCreateObject(u32* keyHandle, u32 type UNUSED, u32 subtype)
{
	for (u32 i = 1; i < MOCK_MAX_KEYS; i++)
	{
		if (!MockKeys[i].Used)
		{
			memset(&MockKeys[i], 0, sizeof(MockKeys[i]));
			MockKeys[i].Used = true;
			MockKeys[i].Subtype = subtype;
			*keyHandle = i;
			return IPC_SUCCESS;
		}
	}
	return IPC_ENOMEM;
}

s32 OSIOSCDeleteObject(u32 keyHandle)
{
	if (keyHandle == 0 || keyHandle >= MOCK_MAX_KEYS || !MockKeys[keyHandle].Used)
		return IPC_EINVAL;
	MockKeys[keyHandle].Used = false;
	MockDeletedKeyCount++;
	return IPC_SUCCESS;
}

s32 OSIOSCImportSecretKey(u32 importedHandle, u32 verifyHandle UNUSED, u32 decryptHandle UNUSED,
                          IOSCSecretKeySecurity flag UNUSED, const u8* signBuffer UNUSED, const u8* ivData UNUSED,
                          const u8* keyBuffer)
{
	if (importedHandle == 0 || importedHandle >= MOCK_MAX_KEYS || !MockKeys[importedHandle].Used)
		return IPC_EINVAL;
	u32 len = (MockKeys[importedHandle].Subtype == HMAC) ? 20U : 16U;
	memcpy(MockKeys[importedHandle].Bytes, keyBuffer, len);
	return IPC_SUCCESS;
}

// Deterministic keyed hash/MAC for verifying key derivation & MAC tamper detection
static void ComputeMockDigest(const u8* key, u32 keyLen, const u8* data, u32 len, u8 out[20])
{
	u8 acc[20];
	for (u32 i = 0; i < 20; i++)
		acc[i] = (u8)(0x31 + i * 7);
	for (u32 i = 0; i < keyLen; i++)
		acc[i % 20] = (u8)((acc[i % 20] * 33U) ^ key[i] ^ (u8)i);
	for (u32 i = 0; i < len; i++)
		acc[i % 20] = (u8)((acc[i % 20] + data[i] + (u8)i) ^ (acc[(i + 7) % 20] << 1));
	memcpy(out, acc, 20);
}

s32 OSIOSCGenerateHash(IOSCHashContext* context UNUSED, const void* inputData, u32 inputSize, u32 chain_flag,
                       void* digest)
{
	if (chain_flag == FinalizeShaState && digest != NULL)
		ComputeMockDigest(NULL, 0, (const u8*)inputData, inputSize, (u8*)digest);
	return IPC_SUCCESS;
}

s32 OSIOSCGenerateBlockMAC(IOSCHashContext* context UNUSED, const void* inputData, u32 inputSize,
                           const void* customData UNUSED, u32 customDataSize UNUSED, u32 keyHandle,
                           HMacCommandType hmacCommand, void* signData)
{
	if (keyHandle == 0 || keyHandle >= MOCK_MAX_KEYS || !MockKeys[keyHandle].Used)
		return IPC_EINVAL;
	if (hmacCommand == (HMacCommandType)2 && signData != NULL)
		ComputeMockDigest(MockKeys[keyHandle].Bytes, 20, (const u8*)inputData, inputSize, (u8*)signData);
	return IPC_SUCCESS;
}

// Reversible 16-byte CBC transform matching AES-128-CBC chaining semantics
s32 OSIOSCEncrypt(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData)
{
	if (keyHandle == 0 || keyHandle >= MOCK_MAX_KEYS || !MockKeys[keyHandle].Used || (dataSize & 0xFU) != 0)
		return IPC_EINVAL;
	u8 prev[16];
	memcpy(prev, ivData, 16);
	const u8* in = (const u8*)inputData;
	u8* out = (u8*)outputData;
	for (u32 off = 0; off < dataSize; off += 16)
	{
		for (u32 b = 0; b < 16; b++)
			out[off + b] = (u8)(in[off + b] ^ prev[b] ^ MockKeys[keyHandle].Bytes[b]);
		memcpy(prev, out + off, 16);
	}
	memcpy(ivData, prev, 16);
	return IPC_SUCCESS;
}

s32 OSIOSCDecrypt(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData)
{
	if (keyHandle == 0 || keyHandle >= MOCK_MAX_KEYS || !MockKeys[keyHandle].Used || (dataSize & 0xFU) != 0)
		return IPC_EINVAL;
	u8 prev[16];
	memcpy(prev, ivData, 16);
	const u8* in = (const u8*)inputData;
	u8* out = (u8*)outputData;
	for (u32 off = 0; off < dataSize; off += 16)
	{
		u8 nextPrev[16];
		memcpy(nextPrev, in + off, 16);
		for (u32 b = 0; b < 16; b++)
			out[off + b] = (u8)(in[off + b] ^ MockKeys[keyHandle].Bytes[b] ^ prev[b]);
		memcpy(prev, nextPrev, 16);
	}
	memcpy(ivData, prev, 16);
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

// Helper for server side: build an encrypted + MAC'd TLS 1.0 record using ctx's ServerWriteKey & ServerMacKey
static void BuildServerEncryptedRecord(const SslContext* ctx, u64 seqNum, const u8* plain, u16 plainLen)
{
	u8 macInput[128];
	for (u32 i = 0; i < 8; i++)
		macInput[i] = (u8)((seqNum >> (56U - i * 8U)) & 0xFFU);
	macInput[8] = TLS_REC_APPLICATION_DATA;
	macInput[9] = 0x03;
	macInput[10] = 0x01;
	macInput[11] = (u8)(plainLen >> 8);
	macInput[12] = (u8)(plainLen & 0xFF);
	memcpy(macInput + 13, plain, plainLen);

	u8 mac[20];
	ComputeMockDigest(MockKeys[ctx->ServerMacKeyHandle].Bytes, 20, macInput, 13U + plainLen, mac);

	u32 bodyLen = plainLen + 20U;
	u8 padVal = (u8)(15U - (bodyLen % 16U));
	u32 paddedLen = bodyLen + padVal + 1U;

	u8 block[128];
	memcpy(block, plain, plainLen);
	memcpy(block + plainLen, mac, 20);
	memset(block + bodyLen, padVal, padVal + 1U);

	u8 iv[16];
	memcpy(iv, ctx->ServerWriteIv, 16);
	MockNextRecv[0] = TLS_REC_APPLICATION_DATA;
	MockNextRecv[1] = 0x03;
	MockNextRecv[2] = 0x01;
	MockNextRecv[3] = (u8)(paddedLen >> 8);
	MockNextRecv[4] = (u8)(paddedLen & 0xFF);
	OSIOSCEncrypt(ctx->ServerWriteKeyHandle, iv, block, paddedLen, MockNextRecv + SSL_RECORD_HDR_LEN);
	MockNextRecvLen = SSL_RECORD_HDR_LEN + paddedLen;
}

// ---- Helpers ----

static SslState State;
static void* QueueBuf[16];

static void ResetEnv(void)
{
	memset(MockKeys, 0, sizeof(MockKeys));
	MockDeletedKeyCount = 0;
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

	for (u32 i = 0; i < SSL_MAX_CONTEXTS; i++)
	{
		IoctlvMessageData vecs[3] = { { outBuf, 32 }, { optBuf, 32 }, { host, sizeof(host) } };
		CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_NEW, 1, 2, vecs), IPC_SUCCESS);
		CHECK_EQUAL((s32)outBuf[0], (s32)i);
	}

	IoctlvMessageData vecs[3] = { { outBuf, 32 }, { optBuf, 32 }, { host, sizeof(host) } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_NEW, 1, 2, vecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_ERR_MAX);

	u32 ctx0[8] ALIGNED(32) = { 0 };
	u32 caId[8] ALIGNED(32) = { 2 };
	IoctlvMessageData caVecs[3] = { { outBuf, 32 }, { ctx0, 32 }, { caId, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_SETBUILTINROOTCA, 1, 2, caVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);
	CHECK(State.Contexts[0].HasRootCa);
}

static void TestEncryptedTlsRecordLayerAndTamperReject(void)
{
	ResetEnv();
	u32 outBuf[8] ALIGNED(32);
	u32 optBuf[8] ALIGNED(32) = { SSL_VERIFY_ROOT_CA };
	char host[32] ALIGNED(32) = "shop.wii.com";

	IoctlvMessageData newVecs[3] = { { outBuf, 32 }, { optBuf, 32 }, { host, sizeof(host) } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_NEW, 1, 2, newVecs), IPC_SUCCESS);
	u32 ctxBuf[8] ALIGNED(32) = { outBuf[0] };

	u32 sockBuf[8] ALIGNED(32) = { 3 };
	IoctlvMessageData connVecs[3] = { { outBuf, 32 }, { ctxBuf, 32 }, { sockBuf, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_CONNECT, 1, 2, connVecs), IPC_SUCCESS);

	// Handshake without Root CA fails
	IoctlvMessageData hsVecs[2] = { { outBuf, 32 }, { ctxBuf, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_HANDSHAKE, 1, 1, hsVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_ERR_VROOTCA);

	// Install Root CA and perform handshake (derives 4 IOSC keys)
	u8 rootDer[32] ALIGNED(32);
	memset(rootDer, 0x30, sizeof(rootDer));
	IoctlvMessageData rootVecs[3] = { { outBuf, 32 }, { ctxBuf, 32 }, { rootDer, sizeof(rootDer) } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_SETROOTCA, 1, 2, rootVecs), IPC_SUCCESS);

	memset(MockNextRecv, 0, sizeof(MockNextRecv));
	MockNextRecv[0] = TLS_REC_HANDSHAKE;
	MockNextRecv[1] = 0x03;
	MockNextRecv[2] = 0x01;
	MockNextRecv[4] = 42;
	MockNextRecv[5] = TLS_HS_SERVER_HELLO;
	memset(MockNextRecv + 11, 0xBB, 32);
	MockNextRecvLen = SSL_RECORD_HDR_LEN + 42;

	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_HANDSHAKE, 1, 1, hsVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);
	CHECK(State.Contexts[0].ClientWriteKeyHandle != 0);
	CHECK(State.Contexts[0].ServerWriteKeyHandle != 0);
	CHECK(State.Contexts[0].ClientMacKeyHandle != 0);
	CHECK(State.Contexts[0].ServerMacKeyHandle != 0);

	// SSL_WRITE encrypts payload + 20-byte MAC + CBC padding (ciphertext != plaintext!)
	const char req[] = "GET / HTTP/1.0\r\n\r\n";
	IoctlvMessageData wrVecs[3] = { { outBuf, 32 }, { ctxBuf, 32 }, { (void*)req, sizeof(req) - 1 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_WRITE, 1, 2, wrVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], (s32)(sizeof(req) - 1));
	CHECK_EQUAL(MockLastSent[0], TLS_REC_APPLICATION_DATA);
	// 18 + 20 MAC = 38 -> padded to 48 bytes ciphertext
	CHECK_EQUAL(MockLastSentLen, SSL_RECORD_HDR_LEN + 48U);
	CHECK(memcmp(MockLastSent + SSL_RECORD_HDR_LEN, req, sizeof(req) - 1) != 0);
	CHECK_EQUAL((u32)State.Contexts[0].WriteSeqNum, 1U);

	// Authentic encrypted server record decrypts and verifies MAC cleanly!
	const char reply[] = "HTTP/1.0 200 OK";
	BuildServerEncryptedRecord(&State.Contexts[0], 0, (const u8*)reply, sizeof(reply) - 1);

	char readBuf[32] ALIGNED(32);
	memset(readBuf, 0, sizeof(readBuf));
	IoctlvMessageData rdVecs[3] = { { outBuf, 32 }, { readBuf, sizeof(readBuf) }, { ctxBuf, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_READ, 2, 1, rdVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], (s32)(sizeof(reply) - 1));
	CHECK_BYTES(readBuf, reply, sizeof(reply) - 1);
	CHECK_EQUAL((u32)State.Contexts[0].ReadSeqNum, 1U);

	// Tampered ciphertext byte must fail MAC/padding verification!
	BuildServerEncryptedRecord(&State.Contexts[0], 1, (const u8*)reply, sizeof(reply) - 1);
	MockNextRecv[SSL_RECORD_HDR_LEN + 3] ^= 0xFF;
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_READ, 2, 1, rdVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_ERR_FAILED);

	// SSL_SHUTDOWN sends encrypted close_notify alert & deletes all 4 IOSC key objects
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_SHUTDOWN, 1, 1, hsVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);
	CHECK_EQUAL(MockLastSent[0], TLS_REC_ALERT);
	CHECK_EQUAL(MockDeletedKeyCount, 4U);
	CHECK(!State.Contexts[0].InUse);
}

static void TestX509CommonNameVerification(void)
{
	ResetEnv();
	u32 outBuf[8] ALIGNED(32);
	u32 optBuf[8] ALIGNED(32) = { SSL_VERIFY_COMMON_NAME };
	char host[32] ALIGNED(32) = "shop.wii.com";

	IoctlvMessageData newVecs[3] = { { outBuf, 32 }, { optBuf, 32 }, { host, sizeof(host) } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_NEW, 1, 2, newVecs), IPC_SUCCESS);
	u32 ctxBuf[8] ALIGNED(32) = { outBuf[0] };

	u32 sockBuf[8] ALIGNED(32) = { 4 };
	IoctlvMessageData connVecs[3] = { { outBuf, 32 }, { ctxBuf, 32 }, { sockBuf, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_CONNECT, 1, 2, connVecs), IPC_SUCCESS);

	// Helper layout: ServerHello (38 bytes body -> 42 total) + Certificate (0x0B) containing DER OID 2.5.4.3 + CN
	const char* badCn = "evil.example";
	memset(MockNextRecv, 0, sizeof(MockNextRecv));
	MockNextRecv[0] = TLS_REC_HANDSHAKE;
	MockNextRecv[1] = 0x03;
	MockNextRecv[2] = 0x01;
	MockNextRecv[5] = TLS_HS_SERVER_HELLO;
	MockNextRecv[8] = 38;
	memset(MockNextRecv + 11, 0xCC, 32);
	u32 certOff = SSL_RECORD_HDR_LEN + 42;
	MockNextRecv[certOff] = TLS_HS_CERTIFICATE;
	MockNextRecv[certOff + 4] = 0x06;
	MockNextRecv[certOff + 5] = 0x03;
	MockNextRecv[certOff + 6] = 0x55;
	MockNextRecv[certOff + 7] = 0x04;
	MockNextRecv[certOff + 8] = 0x03;
	MockNextRecv[certOff + 9] = 0x0C; // UTF8String
	MockNextRecv[certOff + 10] = (u8)strlen(badCn);
	memcpy(MockNextRecv + certOff + 11, badCn, strlen(badCn));
	MockNextRecvLen = certOff + 11 + strlen(badCn);

	// Mismatched CN must return SSL_ERR_VCOMMONNAME (-9)
	IoctlvMessageData hsVecs[2] = { { outBuf, 32 }, { ctxBuf, 32 } };
	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_HANDSHAKE, 1, 1, hsVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_ERR_VCOMMONNAME);

	// Wildcard CN "*.wii.com" matches "shop.wii.com" and completes handshake (sending ChangeCipherSpec!)
	const char* wildCn = "*.wii.com";
	MockNextRecv[certOff + 10] = (u8)strlen(wildCn);
	memcpy(MockNextRecv + certOff + 11, wildCn, strlen(wildCn));
	MockNextRecvLen = certOff + 11 + strlen(wildCn);

	CHECK_EQUAL(SendSslIoctlv(IOCTLV_SSL_HANDSHAKE, 1, 1, hsVecs), IPC_SUCCESS);
	CHECK_EQUAL((s32)outBuf[0], SSL_OK);
	CHECK_EQUAL(MockLastSent[0], TLS_REC_CHANGE_CIPHER_SPEC);
}

int main(void)
{
	TestContextLimitAndCertOptions();
	TestEncryptedTlsRecordLayerAndTamperReject();
	TestX509CommonNameVerification();
	return TestFinish("ssl");
}
