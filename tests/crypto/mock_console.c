/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_console - the heap, queues, crypto engines and keys that iosc needs

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <string.h>

#include "core/defines.h"
#include "crypto/aes.h"
#include "crypto/boot2.h"
#include "crypto/iosc.h"
#include "crypto/iosc_helpers.h"
#include "crypto/keyring.h"
#include "crypto/mock_console.h"
#include "crypto/nand.h"
#include "crypto/otp.h"
#include "crypto/seeprom.h"
#include "filedesc/calls_inner.h"
#include "memory/heaps.h"
#include "messaging/messageQueue.h"
#include "runtime/mock_kernel.h"
#include "runtime/software_engines.h"
#include "runtime/test.h"
#include "scheduler/threads.h"

#define TEST_STACK_TOP 0x1000000
#define UNUSED_STACK   0xDEADBEEF
#define QUEUE_ID       7
#define HEAP_ID        3
#define HEAP_BLOCKS    8
#define HEAP_GUARD     0x5AFEB10C

// the syscalls move to this stack. The first half is only there to see an overflow
static u32 IoscStack[IOSC_STACK_SIZE * 2 / sizeof(u32)] ALIGNED(8) __attribute__((used));
asm(".globl __ioscstack_addr\n.set __ioscstack_addr, IoscStack + 0x2000\n");

typedef struct
{
	bool IsUsed;
	u32 Size;
	u32 Data[16];
	u32 Guard;
} MockHeapBlock;

static MockHeapBlock Heap[HEAP_BLOCKS];
static const MockConsole* Console;
static ThreadInfo Thread = { .DefaultThreadStack = TEST_STACK_TOP };
static bool HasQueueMessage;
static bool EnginesAreBroken;
static IoctlvMessageData DiscRequest[5];
static u32 DiscOffsets[2];
static u32 KeysInUse;

ThreadInfo* CurrentThread = &Thread;
s32 KernelHeapId = HEAP_ID;

static u32 CountKeys(void)
{
	u32 count = 0;
	for (u32 index = 0; index < KEYRING_METADATA_TOTAL_ENTRIES; index++)
		count += KeyringMetadata[index].IsUsed;
	for (u32 index = 0; index < KEYRING_TOTAL_ENTRIES; index++)
		count += (u32)KeyringEntries[index].IsUsed << 16;

	return count;
}

void MockStart(const MockConsole* console)
{
	Console = console;
	for (u32 index = 0; index < ARRAY_LENGTH(IoscStack); index++) IoscStack[index] = UNUSED_STACK;

	IOSC_InitInformation();
	CHECK_EQUAL(IOSC_Init(), IPC_SUCCESS);
	KeysInUse = CountKeys();
}

void MockSetProcess(u32 processId)
{
	Thread.ProcessId = processId;
}

void MockSetBrokenEngines(bool broken)
{
	EnginesAreBroken = broken;
}

const IoctlvMessageData* MockGetDiscRequest(void)
{
	return DiscRequest;
}

void MockCheckResources(void)
{
	MockCheckInterruptsAreEnabled();
	CHECK(HasQueueMessage);
	CHECK_EQUAL(CountKeys(), KeysInUse);
	for (u32 index = 0; index < HEAP_BLOCKS; index++) CHECK(!Heap[index].IsUsed);
}

u32 MockGetIoscStackUse(void)
{
	u32 index = 0;
	while (index < ARRAY_LENGTH(IoscStack) && IoscStack[index] == UNUSED_STACK) index++;

	return sizeof(IoscStack) - index * sizeof(u32);
}

// ---- kernel

void* AllocateOnHeap(s32 heapid, u32 size)
{
	CHECK_EQUAL(heapid, HEAP_ID);
	CHECK(size <= sizeof(Heap[0].Data));
	for (u32 index = 0; index < HEAP_BLOCKS; index++)
	{
		if (Heap[index].IsUsed)
			continue;

		Heap[index] = (MockHeapBlock){ .IsUsed = true, .Size = size, .Guard = HEAP_GUARD };
		Heap[index].Data[(size + 3) / sizeof(u32) % ARRAY_LENGTH(Heap[0].Data)] = HEAP_GUARD;
		return Heap[index].Data;
	}

	return NULL;
}

s32 FreeOnHeap(s32 heapid, void* ptr)
{
	CHECK_EQUAL(heapid, HEAP_ID);
	for (u32 index = 0; index < HEAP_BLOCKS; index++)
	{
		if (ptr != Heap[index].Data)
			continue;

		CHECK(Heap[index].IsUsed);
		CHECK_EQUAL(Heap[index].Data[(Heap[index].Size + 3) / sizeof(u32) % ARRAY_LENGTH(Heap[0].Data)], HEAP_GUARD);
		Heap[index].IsUsed = false;
		return IPC_SUCCESS;
	}

	CHECK(!"the block is not from this heap");
	return IPC_EINVAL;
}

// iosc uses its queue as a lock, there is nobody to wait for in a test
s32 CreateMessageQueue(void** ptr, u32 numberOfMessages)
{
	CHECK(ptr != NULL);
	CHECK_EQUAL(numberOfMessages, 1);
	HasQueueMessage = false;
	return QUEUE_ID;
}

s32 DestroyMessageQueue(const s32 queueId)
{
	(void)queueId;
	CHECK(!"the queue of iosc has to stay");
	return IPC_EINVAL;
}

s32 SendMessageUnsafe(const s32 queueId, void* message, u32 flags)
{
	(void)flags;
	CHECK_EQUAL(queueId, QUEUE_ID);
	CHECK(message == NULL && !HasQueueMessage);
	HasQueueMessage = true;
	return IPC_SUCCESS;
}

s32 SendMessage(const s32 queueId, void* message, u32 flags)
{
	return SendMessageUnsafe(queueId, message, flags);
}

s32 ReceiveMessageUnsafe(const s32 queueId, void** message, u32 flags)
{
	(void)flags;
	CHECK_EQUAL(queueId, QUEUE_ID);
	CHECK(HasQueueMessage);
	HasQueueMessage = false;
	*message = NULL;
	return IPC_SUCCESS;
}

// ---- the aes and sha engines, these free the memory of the request like the real ones

s32 DispatchIoctlv(s32 fd, u32 requestId, u32 vectorInputCount, u32 vectorIOCount, IoctlvMessageData* vectors)
{
	if (EnginesAreBroken)
		return IPC_EACCES;

	if (requestId == VerifyDiscHashes)
	{
		CHECK_EQUAL(fd, SHA_STATIC_FILEDESC);
		CHECK_EQUAL(vectorInputCount + vectorIOCount, ARRAY_LENGTH(DiscRequest));
		memcpy(DiscRequest, vectors, sizeof(DiscRequest));
		// these are on the stack of the caller
		for (u32 index = 0; index < ARRAY_LENGTH(DiscOffsets); index++)
		{
			DiscOffsets[index] = *(const u32*)vectors[2 + index].Data;
			DiscRequest[2 + index].Data = &DiscOffsets[index];
		}
		FreeOnHeap(KernelHeapId, vectors);
		return IPC_SUCCESS;
	}

	CHECK_EQUAL(vectorIOCount, 2);
	if (fd == AES_STATIC_FILEDESC)
	{
		CHECK_EQUAL(vectorInputCount, 2);
		CHECK_EQUAL(vectors[0].Length % sizeof(AESBlock), 0);
		CHECK_EQUAL((u32)vectors[2].Data & 0x1F, 0);
		if (requestId == AES_ENCRYPT)
			SoftwareAesEncrypt(vectors[1].Data, vectors[3].Data, vectors[0].Data, vectors[0].Length,
			                   vectors[2].Data);
		else
			SoftwareAesDecrypt(vectors[1].Data, vectors[3].Data, vectors[0].Data, vectors[0].Length,
			                   vectors[2].Data);
		FreeOnHeap(KernelHeapId, vectors[1].Data);
	}
	else
	{
		CHECK_EQUAL(fd, SHA_STATIC_FILEDESC);
		CHECK_EQUAL(vectorInputCount, 1);
		CHECK_EQUAL((u32)vectors[0].Data & 0x3F, 0);
		SoftwareSha1(vectors[1].Data, requestId, vectors[0].Data, vectors[0].Length, vectors[2].Data);
	}

	FreeOnHeap(KernelHeapId, vectors);
	return IPC_SUCCESS;
}

s32 DispatchIoctlvAsync(s32 fd, u32 requestId, u32 vectorInputCount, u32 vectorIOCount,
                        IoctlvMessageData* vectors, s32 messageQueueId, IpcMessage* message)
{
	(void)messageQueueId;
	(void)message;
	return DispatchIoctlv(fd, requestId, vectorInputCount, vectorIOCount, vectors);
}

// ---- otp and seeprom

u32 OTP_IsSet(void)
{
	return 1;
}

void OTP_GetNgId(u32* ngId)
{
	*ngId = 0x12AB34CD;
}

void OTP_GetRngSeed(u8 seed[OTP_RNGSEED_SIZE])
{
	memcpy(seed, Console->RngSeed, OTP_RNGSEED_SIZE);
}

void OTP_GetKeys(u8 ng_privkey_out[OTP_NGPRIVKEY_SIZE], u8 common_key_out[OTP_COMMONKEY_SIZE],
                 u8 nand_hmac_out[OTP_NANDHMAC_SIZE], u8 nand_key_out[OTP_NANDKEY_SIZE])
{
	memcpy(ng_privkey_out, Console->NgPrivateKey, OTP_NGPRIVKEY_SIZE);
	memset(common_key_out, 0x11, OTP_COMMONKEY_SIZE);
	memset(nand_hmac_out, 0x22, OTP_NANDHMAC_SIZE);
	memset(nand_key_out, 0x33, OTP_NANDKEY_SIZE);
}

void SEEPROM_GetKoreanCommonKey(u8 data[OTP_COMMONKEY_SIZE])
{
	memset(data, 0x44, OTP_COMMONKEY_SIZE);
}

void SEEPROM_GetIdsAndNg(char ms_id_str[0x40], char ca_id_str[0x40], u32* ng_key_id, char ng_id_str[0x40],
                         u8 ng_signature[60])
{
	// the real one leaves whatever was behind the names
	memset(ms_id_str, 0xAA, 0x40);
	memset(ca_id_str, 0xAA, 0x40);
	memset(ng_id_str, 0xAA, 0x40);
	strlcpy(ms_id_str, Console->MsName, 0x40);
	strlcpy(ca_id_str, Console->CaName, 0x40);
	strlcpy(ng_id_str, Console->NgName, 0x40);
	*ng_key_id = Console->NgKeyId;
	memcpy(ng_signature, Console->NgSignature, sizeof(ECCSignature));
}

s32 SEEPROM_GetPRNGSeed(void)
{
	return (s32)Console->BootCount;
}

s32 SEEPROM_UpdatePRNGSeed(void)
{
	return IPC_SUCCESS;
}

s32 BOOT2_GetVersion(void)
{
	return 4;
}

s32 BOOT2_GetUnk1(void)
{
	return 0;
}

s32 BOOT2_GetUnk2(void)
{
	return 0;
}

s32 NAND_GetGen(void)
{
	return 1;
}

s32 BOOT2_UpdateVersion(void)
{
	return IPC_SUCCESS;
}

s32 BOOT2_UpdateUnk1(void)
{
	return IPC_SUCCESS;
}

s32 BOOT2_UpdateUnk2(void)
{
	return IPC_SUCCESS;
}

s32 NAND_UpdateGen(void)
{
	return IPC_SUCCESS;
}
