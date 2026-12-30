/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	sha_test - the thread of the sha engine: hashes, hmac and the hashes of a disc

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/keyring.h>
#include <ios/processor.h>
#include <string.h>

#include "core/hollywood.h"
#include "crypto/hmac.h"
#include "crypto/iosc.h"
#include "crypto/iosc_hash.h"
#include "crypto/iosc_helpers.h"
#include "crypto/keyring.h"
#include "crypto/otp.h"
#include "crypto/seeprom.h"
#include "crypto/sha.h"
#include "filedesc/calls_inner.h"
#include "filedesc/filedesc_types.h"
#include "interrupt/irq.h"
#include "memory/ahb.h"
#include "memory/heaps.h"
#include "memory/memory.h"
#include "messaging/messageQueue.h"
#include "messaging/resourceManager.h"
#include "panic.h"
#include "runtime/software_engines.h"
#include "runtime/test.h"
#include "runtime/test_heap.h"

#define EVENT_QUEUE      1
#define REQUEST_QUEUE    2
#define SHA_GENERATE_IRQ 0x40000000
#define MAX_HASH_SIZE    0x10000

void SwitchStack(u32* savedStack, u32 newStack);

s32 KernelHeapId = 7;

static TestHeap Heap;
static u8 HeapMemory[0x400] ALIGNED(0x20);
static u32 HandlerStack[0x200] ALIGNED(8);
static u32 HandlerStackPointer, TestStackPointer;
static IpcMessage Message;
static bool HasMessage, HasStopped;
static s32 Result;
static u8 Data[MAX_HASH_SIZE + SHA_BLOCK_SIZE] ALIGNED(0x40);

// ---- the kernel. The thread runs until it waits for a request

static void StartEngine(void)
{
	u32* stack = &HandlerStack[ARRAY_LENGTH(HandlerStack) - 10];
	stack[8] = (u32)ShaEngineHandler;
	HandlerStackPointer = (u32)stack;
	HasMessage = HasStopped = false;
	TestHeapReset(&Heap, HeapMemory, sizeof(HeapMemory));
	SwitchStack(&TestStackPointer, HandlerStackPointer);
}

s32 DispatchIoctlv(s32 fd, u32 requestId, u32 vectorInputCount, u32 vectorIOCount, IoctlvMessageData* vectors)
{
	CHECK_EQUAL(fd, SHA_STATIC_FILEDESC);
	Message.Request.Command = IOS_IOCTLV;
	Message.Request.Message.Ioctlv.Ioctl = requestId;
	Message.Request.Message.Ioctlv.InputArgc = vectorInputCount;
	Message.Request.Message.Ioctlv.IoArgc = vectorIOCount;
	Message.Request.Message.Ioctlv.MessageData = vectors;
	HasMessage = true;
	Result = 1;
	SwitchStack(&TestStackPointer, HandlerStackPointer);
	return Result;
}

s32 DispatchIoctlvAsync(s32 fd UNUSED, u32 requestId UNUSED, u32 vectorInputCount UNUSED, u32 vectorIOCount UNUSED,
                        IoctlvMessageData* vectors UNUSED, s32 messageQueueId UNUSED, IpcMessage* message UNUSED)
{
	CHECK(!"no test is asynchronous");
	return IPC_EINVAL;
}

s32 ReceiveMessage(const s32 queueId, void** message, u32 flags UNUSED)
{
	if (queueId == EVENT_QUEUE)
	{
		CHECK((read32(SHA_CMD) & SHA_GENERATE_IRQ) != 0);
		return IPC_SUCCESS;
	}

	CHECK_EQUAL(queueId, REQUEST_QUEUE);
	while (!HasMessage) SwitchStack(&HandlerStackPointer, TestStackPointer);
	HasMessage = false;
	*message = &Message;
	return IPC_SUCCESS;
}

s32 ResourceReply(IpcMessage* message, s32 requestReturnValue)
{
	CHECK(message == &Message);
	Result = requestReturnValue;
	return IPC_SUCCESS;
}

// the console stops, so the thread never goes on
void panic(const char* format UNUSED, ...)
{
	HasStopped = true;
	while (true) SwitchStack(&HandlerStackPointer, TestStackPointer);
}

s32 CreateMessageQueue(void** ptr UNUSED, u32 numberOfMessages)
{
	return numberOfMessages == 1 ? EVENT_QUEUE : REQUEST_QUEUE;
}

s32 RegisterEventHandler(const u8 device, const s32 queueid, void* message)
{
	CHECK(device == IRQ_SHA1 && queueid == EVENT_QUEUE && message == NULL);
	return IPC_SUCCESS;
}

s32 RegisterResourceManager(const char* devicePath, const s32 queueid)
{
	CHECK(strncmp(devicePath, "/dev/sha", 9) == 0 && queueid == REQUEST_QUEUE);
	return IPC_SUCCESS;
}

void* AllocateOnHeap(s32 heapid, u32 size)
{
	CHECK_EQUAL(heapid, KernelHeapId);
	return TestHeapAllocate(&Heap, size, 0x20);
}

s32 FreeOnHeap(s32 heapid, void* ptr)
{
	CHECK_EQUAL(heapid, KernelHeapId);
	CHECK(TestHeapFree(&Heap, ptr));
	return IPC_SUCCESS;
}

u32 VirtualToPhysical(u32 virtualAddress)
{
	return virtualAddress;
}

void DCFlushRange(const void* start UNUSED, u32 size UNUSED)
{
}

void AhbFlushTo(AHBDEV type UNUSED)
{
}

// ---- what the keyring starts with, no test uses these keys

void OTP_GetNgId(u32* ngId)
{
	*ngId = 0;
}

void OTP_GetRngSeed(u8 seed[OTP_RNGSEED_SIZE])
{
	memset(seed, 0, OTP_RNGSEED_SIZE);
}

void OTP_GetKeys(u8 ng_privkey_out[OTP_NGPRIVKEY_SIZE], u8 common_key_out[OTP_COMMONKEY_SIZE],
                 u8 nand_hmac_out[OTP_NANDHMAC_SIZE], u8 nand_key_out[OTP_NANDKEY_SIZE])
{
	memset(ng_privkey_out, 0, OTP_NGPRIVKEY_SIZE);
	memset(common_key_out, 0, OTP_COMMONKEY_SIZE);
	memset(nand_hmac_out, 0, OTP_NANDHMAC_SIZE);
	memset(nand_key_out, 0, OTP_NANDKEY_SIZE);
}

void SEEPROM_GetKoreanCommonKey(u8 data[OTP_COMMONKEY_SIZE])
{
	memset(data, 0, OTP_COMMONKEY_SIZE);
}

s32 IOSC_BOOT2_GetVersion(void)
{
	return 0;
}

s32 IOSC_BOOT2_GetUnk1(void)
{
	return 0;
}

s32 IOSC_BOOT2_GetUnk2(void)
{
	return 0;
}

s32 IOSC_NAND_GetGen(void)
{
	return 0;
}

// ---- tests

static void FillRandom(void* output, u32 size)
{
	static u32 random = 0x12345678;
	for (u32 index = 0; index < size; index++)
	{
		random = random * 1664525 + 1013904223;
		((u8*)output)[index] = (u8)(random >> 24);
	}
}

static void Sha1(const void* data, u32 size, FinalShaHash hash)
{
	ShaContext context;
	SoftwareSha1(&context, InitShaState, NULL, 0, hash);
	SoftwareSha1(&context, FinalizeShaState, data, size, hash);
}

static void TestHashes(void)
{
	const u32 sizes[] = { 0, 1, 55, 56, 63, 64, 65, 119, 120, 128, 0x3FF, MAX_HASH_SIZE };
	IOSCHashContext context;
	FinalShaHash hash, expected;

	FillRandom(Data, sizeof(Data));
	for (u32 index = 0; index < ARRAY_LENGTH(sizes); index++)
	{
		Sha1(Data, sizes[index], expected);
		CHECK_EQUAL(GenerateHash(&context, NULL, 0, InitShaState, NULL, -1, NULL), IPC_SUCCESS);
		CHECK_EQUAL(GenerateHash(&context, Data, sizes[index], FinalizeShaState, hash, -1, NULL), IPC_SUCCESS);
		CHECK_BYTES(hash, expected, sizeof(hash));
	}

	// the same in 3 steps
	Sha1(Data, 0x155, expected);
	CHECK_EQUAL(GenerateHash(&context, Data, 0x40, InitShaState, NULL, -1, NULL), IPC_SUCCESS);
	CHECK_EQUAL(GenerateHash(&context, Data + 0x40, 0x80, ContributeShaState, NULL, -1, NULL), IPC_SUCCESS);
	CHECK_EQUAL(GenerateHash(&context, Data + 0xC0, 0x95, FinalizeShaState, hash, -1, NULL), IPC_SUCCESS);
	CHECK_BYTES(hash, expected, sizeof(hash));

	CHECK_EQUAL(GenerateHash(&context, Data + 0x20, 0x40, InitShaState, NULL, -1, NULL), IOSC_INVALID_ALIGN);
	CHECK_EQUAL(GenerateHash(&context, Data, 0x41, ContributeShaState, NULL, -1, NULL), IOSC_INVALID_SIZE);
	CHECK_EQUAL(GenerateHash(&context, Data, sizeof(Data), InitShaState, NULL, -1, NULL), IOSC_INVALID_SIZE);
	CHECK_EQUAL(GenerateHash(&context, Data, 0x40, VerifyDiscHashes, NULL, -1, NULL), IPC_EINVAL);
	CHECK_EQUAL(Heap.BlockCount, 0);
}

static void TestHmac(void)
{
	// the first test of RFC 2202
	const FinalShaHash expected = { 0xB6173186, 0x55057264, 0xE28BC0B6, 0xFB378C8E, 0xF146BE00 };
	IOSCHashContext context;
	FinalShaHash hash;
	u8 key[0x14];
	u32 keyHandle;

	memset(key, 0x0B, sizeof(key));
	memcpy(Data, "Hi There", 8);
	CHECK_EQUAL(Keyring_CreateKey(&keyHandle, PrivateKey, HMAC), IPC_SUCCESS);
	CHECK_EQUAL(Keyring_SetKey(keyHandle, key, sizeof(key)), IPC_SUCCESS);
	CHECK_EQUAL(GenerateBlockMAC(&context, NULL, 0, NULL, 0, keyHandle, InitHMacState, NULL, -1, NULL), IPC_SUCCESS);
	CHECK_EQUAL(GenerateBlockMAC(&context, Data, 8, NULL, 0, keyHandle, FinalizeHmacState, hash, -1, NULL), IPC_SUCCESS);
	CHECK_BYTES(hash, expected, sizeof(hash));
	CHECK_EQUAL(Keyring_DeleteKey(keyHandle), IPC_SUCCESS);
	CHECK_EQUAL(Heap.BlockCount, 0);
}

static DiscClusterHashes Hashes ALIGNED(0x40);
static FinalShaHash H3;

// the tables also have the hashes of other clusters, these can be anything
static void MakeCluster(u32 h1Index, u32 h2Index)
{
	FillRandom(Data, sizeof(Data));
	FillRandom(&Hashes, sizeof(Hashes));
	for (u32 index = 0; index < DISC_CLUSTER_BLOCKS; index++)
		Sha1(Data + index * DISC_BLOCK_SIZE, DISC_BLOCK_SIZE, Hashes.H0[index]);
	Sha1(Hashes.H0, sizeof(Hashes.H0), Hashes.H1[h1Index]);
	Sha1(Hashes.H1, sizeof(Hashes.H1), Hashes.H2[h2Index]);
	Sha1(Hashes.H2, sizeof(Hashes.H2), H3);
}

static void CheckBadCluster(void* changed, u32 h1Index, u32 h2Index)
{
	const u8 behind = Data[DISC_CLUSTER_DATA_SIZE];

	*(u8*)changed ^= 0x10;
	CheckDiscHashes(Data, &Hashes, h1Index, h2Index, H3);
	CHECK(HasStopped);
	for (u32 index = 0; index < DISC_CLUSTER_DATA_SIZE; index += 0x3FF) CHECK_EQUAL(Data[index], 0xA5);
	CHECK_EQUAL(Data[DISC_CLUSTER_DATA_SIZE - 1], 0xA5);
	CHECK_EQUAL(Data[DISC_CLUSTER_DATA_SIZE], behind);
	StartEngine();
}

static void TestDisc(void)
{
	const u8 positions[][2] = { { 0, 0 }, { 7, 0 }, { 0, 7 }, { 7, 7 }, { 3, 5 } };

	for (u32 index = 0; index < ARRAY_LENGTH(positions); index++)
	{
		FinalShaHash before, after;
		MakeCluster(positions[index][0], positions[index][1]);
		Sha1(Data, sizeof(Data), before);
		CHECK_EQUAL(CheckDiscHashes(Data, &Hashes, positions[index][0], positions[index][1], H3), IPC_SUCCESS);
		CHECK(!HasStopped);
		Sha1(Data, sizeof(Data), after);
		CHECK_BYTES(after, before, sizeof(after));
		CHECK_EQUAL(Heap.BlockCount, 0);
	}

	CHECK_EQUAL(CheckDiscHashes(Data, &Hashes, DISC_HASHES_PER_LEVEL, 0, H3), IOSC_EINVAL);
	CHECK_EQUAL(CheckDiscHashes(Data, &Hashes, 0, DISC_HASHES_PER_LEVEL, H3), IOSC_EINVAL);
	CHECK(!HasStopped);

	// one bit is different, in every table and in the hash of the group
	void* const changes[] = { &Data[0],          &Data[DISC_CLUSTER_DATA_SIZE - 1],
		                      &Hashes.H0[30][4], &Hashes.H1[2][0],
		                      &Hashes.H1[6][3],  &Hashes.H2[1][0],
		                      &Hashes.H2[7][4],  &H3[4] };
	for (u32 index = 0; index < ARRAY_LENGTH(changes); index++)
	{
		MakeCluster(2, 1);
		CheckBadCluster(changes[index], 2, 1);
	}

	// a good cluster from another place of the disc
	u8 unused = 0;
	MakeCluster(2, 1);
	CheckBadCluster(&unused, 1, 1);
	MakeCluster(2, 1);
	CheckBadCluster(&unused, 2, 2);
}

int main(void)
{
	Keyring_Init();
	StartEngine();

	TestHashes();
	TestHmac();
	TestDisc();
	return TestFinish("sha");
}
