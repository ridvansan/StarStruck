/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_ios - the kernel for ES: its syscalls, and sending it messages

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <fs/ioctls.h>
#include <ios/errno.h>
#include <ios/printk.h>
#include <ios/syscalls.h>
#include <string.h>

#include "content/content.h"
#include "crypto/iosc.h"
#include "crypto/mock_console.h"
#include "es.h"
#include "es/mock_ios.h"
#include "es/mock_nand.h"
#include "es/test_titles.h"
#include "launch/active_title.h"
#include "runtime/test.h"
#include "runtime/test_heap.h"
#include "scheduler/threads.h"

#define HEAP_SIZE       0xC0000 // the size of the heap of the kernel
#define ES_STACK_SIZE   0x4000  // the size in the Makefile of ES
#define ES_PROCESS_ID   1
#define PPC_PROCESS_ID  15
#define ES_QUEUE_ID     5
#define ES_TIMER_ID     6
#define DI_HANDLE       0x30
#define MAX_ES_HANDLES  3
#define UNUSED_STACK    0xDEADBEEF
#define SAVED_REGISTERS 9
#define UNLIMITED       ((u32) - 1)

int EsMain(void);
void EsClearMemory(void);
void SwitchStack(u32* savedStack, u32 newStack);
s32 CallOnStack(const void* function, const u32 arguments[8], u32 stackTop);

MockIos Kernel;

static u8 HeapMemory[HEAP_SIZE] ALIGNED(0x40);
static TestHeap Heap;
static u32 AllocationsLeft;
static bool HadNoMemory;

static u32 EsStack[ES_STACK_SIZE / sizeof(u32)] ALIGNED(8);
static u32 SyscallStack[0x400] ALIGNED(8);
static u32 EsStackPointer, TestStackPointer;
static bool IsReloaded;

static void* NextMessage;
static void* TimerMessage;
static s32 LastResult;
static bool HasReply;
static s32 OpenHandles[MAX_ES_HANDLES];
static u32 KeysAtStart;

// ---- running ES

static void EndOfStack(void)
{
	EsMain();
	CHECK(!"ES has to run forever");
	SwitchStack(&EsStackPointer, TestStackPointer);
}

static void RunEs(void)
{
	CHECK(!IsReloaded);
	MockSetProcess(ES_PROCESS_ID);
	SwitchStack(&TestStackPointer, EsStackPointer);
	CHECK(EsStack[0] == UNUSED_STACK);
}

static u32 CountKeys(void)
{
	u32 count = 0;
	for (u32 index = 0; index < KEYRING_METADATA_TOTAL_ENTRIES; index++)
		count += KeyringMetadata[index].IsUsed;

	return count;
}

void EsReset(void)
{
	static bool isConsoleStarted = false;

	if (!isConsoleStarted)
	{
		static const u8 rngSeed[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
		static MockConsole console;

		console = (MockConsole){ NgPrivateKey.Data, rngSeed,         1,
			                     "MS00000002",      "CA00000001",    "NG12ab34cd",
			                     CONSOLE_KEY_ID,    NgSignature.Data };
		MockStart(&console);
		CurrentThread->DefaultThreadStack = (u32)&SyscallStack[ARRAY_LENGTH(SyscallStack)];
		KeysAtStart = CountKeys();
		for (u32 index = 0; index < ARRAY_LENGTH(EsStack); index++) EsStack[index] = UNUSED_STACK;
		isConsoleStarted = true;
	}

	memset(&Kernel, 0, sizeof(Kernel));
	Kernel.IosVersion = Ios.Title.Id << 16 | 0x1820;
	Kernel.CoreClock = 243;
	NandReset();
}

void EsStart(void)
{
	u32* registers = &EsStack[ARRAY_LENGTH(EsStack) - SAVED_REGISTERS - 1];

	TestHeapReset(&Heap, HeapMemory, sizeof(HeapMemory));
	EsSetAllocationLimit(UNLIMITED);
	memset(registers, 0, SAVED_REGISTERS * sizeof(u32));
	registers[SAVED_REGISTERS - 1] = (u32)EndOfStack;
	EsStackPointer = (u32)registers;
	IsReloaded = false;
	RunEs();
}

void EsStop(void)
{
	// without a new kernel ES can clean up, that should not leave anything in the memory
	for (u32 index = 0; !IsReloaded && index < MAX_ES_HANDLES; index++)
	{
		if (OpenHandles[index] != 0)
			EsClose(OpenHandles[index]);
	}
	if (!IsReloaded)
	{
		ResetActiveTitle();
		CHECK_EQUAL(Heap.BlockCount, 0);
	}

	EsClearMemory();
	memset(&ActiveTitle, 0, sizeof(ActiveTitle));
	memset(OpenHandles, 0, sizeof(OpenHandles));
	Heap.BlockCount = 0;
	for (u32 key = KEYRING_CUSTOM_START_INDEX; key < KEYRING_METADATA_TOTAL_ENTRIES; key++)
		OSIOSCDeleteObject(key);
	NandSetChangeLimit(NAND_NO_LIMIT);
	NandRestart();
	Kernel.IsTimerRunning = false;
	Kernel.ModuleCount = 0;
}

// ---- messages

s32 EsSendRequest(const IpcRequest* request)
{
	static IpcMessage message;

	message.Request = *request;
	NextMessage = &message;
	HasReply = false;
	RunEs();
	CHECK(HasReply);
	return LastResult;
}

void EsSendTimer(void)
{
	CHECK(Kernel.IsTimerRunning);
	NextMessage = TimerMessage;
	RunEs();
}

s32 EsOpenPath(const char* path, u32 userId)
{
	const IpcRequest request = { .Command = IOS_OPEN, .Message.Open = { (char*)path, NoAccess, userId, 0 } };
	const s32 handle = EsSendRequest(&request);

	for (u32 index = 0; handle > 0 && index < MAX_ES_HANDLES; index++)
	{
		CHECK(OpenHandles[index] != handle);
		if (OpenHandles[index] != 0)
			continue;

		OpenHandles[index] = handle;
		break;
	}

	return handle;
}

s32 EsOpen(u32 userId)
{
	const s32 handle = EsOpenPath(ES_DEVICE_NAME, userId);
	CHECK(handle > 0);
	return handle;
}

s32 EsClose(s32 handle)
{
	const IpcRequest request = { .Command = IOS_CLOSE, .FileDescriptor = handle };

	for (u32 index = 0; index < MAX_ES_HANDLES; index++)
	{
		if (OpenHandles[index] == handle)
			OpenHandles[index] = 0;
	}

	return EsSendRequest(&request);
}

s32 EsIoctlv(s32 handle, u32 command, u32 inputCount, u32 ioCount, IoctlvMessageData* vectors)
{
	const IpcRequest request = { .Command = IOS_IOCTLV,
		                         .FileDescriptor = handle,
		                         .Message.Ioctlv = { command, inputCount, ioCount, vectors } };
	return EsSendRequest(&request);
}

// ---- checks

void EsCheckResources(u32 transferCount, u32 openFileCount, u32 keyCount)
{
	CHECK_EQUAL(Heap.BlockCount, transferCount + (ActiveTitle.Ticket != NULL ? 2 : 0));
	CHECK((ActiveTitle.Ticket == NULL) == (ActiveTitle.Tmd == NULL));
	CHECK_EQUAL(NandGetOpenCount(), openFileCount);
	CHECK_EQUAL(CountKeys(), KeysAtStart + keyCount);
}

void EsSetAllocationLimit(u32 count)
{
	AllocationsLeft = count;
	HadNoMemory = false;
}

bool EsHadNoMemory(void)
{
	return HadNoMemory;
}

u32 EsGetStackUse(void)
{
	u32 index = 0;
	while (index < ARRAY_LENGTH(EsStack) && EsStack[index] == UNUSED_STACK) index++;

	return sizeof(EsStack) - index * sizeof(u32);
}

int printk(const char* format UNUSED, ...)
{
	return 0;
}

// ---- syscalls: messages, memory and processes

s32 OSCreateMessageQueue(void* queue, u32 size)
{
	CHECK(queue != NULL && size == 1);
	return ES_QUEUE_ID;
}

s32 OSRegisterResourceManager(const char* path, const s32 queueId)
{
	CHECK_EQUAL(queueId, ES_QUEUE_ID);
	CHECK_EQUAL(strcmp(path, "/dev/es"), 0);
	return IPC_SUCCESS;
}

s32 OSReceiveMessage(s32 queueId, void* message, MessageQueueFlags flags)
{
	CHECK_EQUAL(queueId, ES_QUEUE_ID);
	CHECK_EQUAL(flags, None);
	SwitchStack(&EsStackPointer, TestStackPointer);
	*(void**)message = NextMessage;
	return IPC_SUCCESS;
}

s32 OSResourceReply(IpcMessage* message, s32 result)
{
	CHECK(message == NextMessage && !HasReply);
	HasReply = true;
	LastResult = result;
	return IPC_SUCCESS;
}

s32 OSCreateTimer(u32 delayUs, u32 periodUs, const s32 queueId, void* message)
{
	CHECK(delayUs == 0 && periodUs == 0);
	CHECK_EQUAL(queueId, ES_QUEUE_ID);
	TimerMessage = message;
	return ES_TIMER_ID;
}

s32 OSRestartTimer(s32 timerId, u32 timeUs, u32 repeatTimeUs)
{
	CHECK_EQUAL(timerId, ES_TIMER_ID);
	CHECK_EQUAL(timeUs, repeatTimeUs);
	Kernel.IsTimerRunning = true;
	Kernel.TimerSeconds = timeUs / 1000000;
	return IPC_SUCCESS;
}

s32 OSStopTimer(s32 timerId)
{
	CHECK_EQUAL(timerId, ES_TIMER_ID);
	Kernel.IsTimerRunning = false;
	return IPC_SUCCESS;
}

void* OSAlignedAllocateMemory(s32 heapId, u32 size, u32 alignment)
{
	CHECK_EQUAL(heapId, 0);
	CHECK(size != 0);
	if (AllocationsLeft == 0)
	{
		HadNoMemory = true;
		return NULL;
	}

	if (AllocationsLeft != UNLIMITED)
		AllocationsLeft--;
	return TestHeapAllocate(&Heap, size, alignment);
}

s32 OSFreeMemory(s32 heapId, void* memory)
{
	CHECK_EQUAL(heapId, 0);
	CHECK(TestHeapFree(&Heap, memory));
	return IPC_SUCCESS;
}

s32 OSGetProcessId(void)
{
	return ES_PROCESS_ID;
}

s32 OSSetThreadPriority(s32 threadId, s32 priority)
{
	CHECK(threadId == 0 && priority > 0 && priority < 0x80);
	return IPC_SUCCESS;
}

s32 OSSetUID(u32 processId, u32 userId)
{
	if (processId == PPC_PROCESS_ID)
		Kernel.PpcUserId = userId;
	else
		CHECK(processId == ES_PROCESS_ID && userId == 0);
	return IPC_SUCCESS;
}

s32 OSSetGID(u32 processId, u16 groupId)
{
	if (processId == PPC_PROCESS_ID)
		Kernel.PpcGroupId = groupId;
	else
		CHECK(processId == ES_PROCESS_ID && groupId == 0);
	return IPC_SUCCESS;
}

s32 OSGetProcessPriorities(ProcessPriority* priorities, u32 count)
{
	memset(priorities, 0x11, count * sizeof(ProcessPriority));
	return IPC_SUCCESS;
}

s32 OSSetProcessPriorities(const ProcessPriority* priorities, u32 count)
{
	return count != 0 && *(const u8*)priorities == 0x22 ? IPC_SUCCESS : IPC_EINVAL;
}

// ---- syscalls: launching and rights

u32 OSGetIosVersion(void)
{
	return Kernel.IosVersion;
}

u32 OSGetCoreClock(void)
{
	return Kernel.CoreClock;
}

s32 OSLaunchModule(const char* path)
{
	CHECK(NandExists(path));
	CHECK(Kernel.ModuleCount < MAX_MOCK_MODULES);
	strlcpy(Kernel.ModulePaths[Kernel.ModuleCount++], path, sizeof(Kernel.ModulePaths[0]));
	return IPC_SUCCESS;
}

s32 OSLoadBinary(const char* path)
{
	CHECK(NandExists(path));
	strlcpy(Kernel.BinaryPath, path, sizeof(Kernel.BinaryPath));
	return Kernel.LaunchResult;
}

s32 OSLoadKernel(const char* path, s32 suspendBroadway, u32 version)
{
	CHECK(NandExists(path));
	strlcpy(Kernel.KernelPath, path, sizeof(Kernel.KernelPath));
	Kernel.IsPpcStopped = suspendBroadway != 0;
	Kernel.KernelVersion = version;
	if (Kernel.LaunchResult != IPC_SUCCESS)
		return Kernel.LaunchResult;

	// everything that runs is replaced, so nobody is there to return to
	IsReloaded = true;
	HasReply = true;
	LastResult = IPC_SUCCESS;
	SwitchStack(&EsStackPointer, TestStackPointer);
	return IPC_EINVAL;
}

s32 OSSetAhbProtection(bool ppcHasAccess)
{
	Kernel.HasPpcAhbAccess = ppcHasAccess;
	return IPC_SUCCESS;
}

s32 OSSetIpcAccessRights(const u8* rights)
{
	memcpy(Kernel.IpcRights, rights, sizeof(Kernel.IpcRights));
	Kernel.IpcRightsCount++;
	return IPC_SUCCESS;
}

// ---- syscalls: files

s32 OSOpenFD(const char* path, int mode)
{
	if (strcmp(path, "/dev/di") == 0)
		return Kernel.HasDi ? DI_HANDLE : IPC_ENOENT;

	return NandOpen(path, mode);
}

s32 OSCloseFD(s32 fd)
{
	return fd == DI_HANDLE ? IPC_SUCCESS : NandIsHandle(fd) ? NandClose(fd) : IPC_EINVAL;
}

s32 OSReadFD(s32 fd, void* data, u32 size)
{
	return NandIsHandle(fd) ? NandRead(fd, data, size) : IPC_EINVAL;
}

s32 OSWriteFD(s32 fd, const void* data, u32 size)
{
	return NandIsHandle(fd) ? NandWrite(fd, data, size) : IPC_EINVAL;
}

s32 OSSeekFD(s32 fd, s32 offset, s32 origin)
{
	return NandIsHandle(fd) ? NandSeek(fd, offset, origin) : IPC_EINVAL;
}

s32 OSIoctlFD(s32 fd, u32 command, void* input, u32 inputLength, void* output, u32 outputLength)
{
	if (fd == DI_HANDLE)
	{
		CHECK(command == 0x8E && inputLength == 0x20);
		memcpy(Kernel.DiCommand, input, sizeof(Kernel.DiCommand));
		return 1;
	}

	return NandIsHandle(fd) ? NandIoctl(fd, command, input, inputLength, output, outputLength) : IPC_EINVAL;
}

s32 OSIoctlvFD(s32 fd, u32 command, u32 inputCount, u32 ioCount, IoctlvMessageData* vectors)
{
	CHECK(NandIsHandle(fd) && command == IOCTLV_READDIR);
	CHECK((inputCount == 1 && ioCount == 1) || (inputCount == 2 && ioCount == 2));
	return inputCount == 1 ? NandReadDirectory(vectors[0].Data, NULL, vectors[1].Data) :
	                         NandReadDirectory(vectors[0].Data, vectors[2].Data, vectors[3].Data);
}

// ---- syscalls: crypto, this is the code of the kernel. It runs on a stack of the kernel and takes that one along

#define SYSCALL(function, ...) \
	CallOnStack((const void*)(function), (const u32[8]){ __VA_ARGS__ }, (u32) & SyscallStack[ARRAY_LENGTH(SyscallStack)])

s32 OSIOSCCreateObject(u32* keyHandle, u32 type, u32 subtype)
{
	return SYSCALL(IOSC_CreateObject, (u32)keyHandle, type, subtype);
}

s32 OSIOSCDeleteObject(u32 keyHandle)
{
	return SYSCALL(IOSC_DeleteObject, keyHandle);
}

s32 OSIOSCImportSecretKey(u32 importedHandle, u32 verifyHandle, u32 decryptHandle, IOSCSecretKeySecurity flag,
                          const u8* signBuffer, const u8* ivData, const u8* keyBuffer)
{
	return SYSCALL(IOSC_ImportSecretKey, importedHandle, verifyHandle, decryptHandle, flag, (u32)signBuffer,
	               (u32)ivData, (u32)keyBuffer);
}

s32 OSIOSCImportPublicKey(const void* keyData, const void* metadata, u32 keyHandle)
{
	return SYSCALL(IOSC_ImportPublicKey, (u32)keyData, (u32)metadata, keyHandle);
}

s32 OSIOSCComputeSharedKey(u32 privateKeyHandle, u32 publicKeyHandle, u32 sharedKeyHandle)
{
	return SYSCALL(IOSC_ComputeSharedKey, privateKeyHandle, publicKeyHandle, sharedKeyHandle);
}

s32 OSGetIOSCData(u32 keyHandle, u32* value)
{
	return SYSCALL(IOSC_GetData, keyHandle, (u32)value);
}

s32 OSIOSCEncrypt(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData)
{
	return SYSCALL(IOSC_Encrypt, keyHandle, (u32)ivData, (u32)inputData, dataSize, (u32)outputData);
}

s32 OSIOSCDecrypt(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData)
{
	return SYSCALL(IOSC_Decrypt, keyHandle, (u32)ivData, (u32)inputData, dataSize, (u32)outputData);
}

s32 OSIOSCGenerateHash(IOSCHashContext* context, const void* inputData, u32 inputSize, u32 flags, void* digest)
{
	return SYSCALL(IOSC_GenerateHash, (u32)context, (u32)inputData, inputSize, flags, (u32)digest);
}

s32 OSIOSCVerifyPublicKeySign(const void* hash, u32 hashSize, u32 publicKeyHandle, const void* signature)
{
	return SYSCALL(IOSC_VerifyPublicKeySign, (u32)hash, hashSize, publicKeyHandle, (u32)signature);
}

s32 OSIOSCGeneratePublicKeySign(const void* hash, u32 hashSize, u32 privateKeyHandle, void* signature)
{
	return SYSCALL(IOSC_GeneratePublicKeySign, (u32)hash, hashSize, privateKeyHandle, (u32)signature);
}

s32 OSIOSCGenerateKey(u32 keyHandle)
{
	return SYSCALL(IOSC_GenerateKey, keyHandle);
}

s32 OSIOSCImportCertificate(const void* certificate, u32 signerHandle, u32 publicKeyHandle)
{
	return SYSCALL(IOSC_ImportCertificate, (u32)certificate, signerHandle, publicKeyHandle);
}

s32 OSIOSCGetDeviceCertificate(ECCCert* certificate)
{
	return SYSCALL(IOSC_GetDeviceCertificate, (u32)certificate);
}

s32 OSIOSCGenerateCertificate(u32 privateKeyHandle, const char* name, ECCCert* certificate)
{
	return SYSCALL(IOSC_GenerateCertificate, privateKeyHandle, (u32)name, (u32)certificate);
}

s32 OSIOSCSetOwnership(u32 keyHandle, u32 owners)
{
	return SYSCALL(IOSC_SetOwnership, keyHandle, owners);
}

s32 OSIOSCGetOwnership(u32 keyHandle, u32* owners)
{
	return SYSCALL(IOSC_GetOwnership, keyHandle, (u32)owners);
}
