/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	syscallcore - internal communications over software interrupts

	Copyright (C) 2021	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

//required pragma to make GCC not optimize out our parameters/calls
#pragma once
#pragma GCC push_options
#pragma GCC optimize("O1")
#include "types.h"
#include "ios/ipc.h"
#include "ios/ahb.h"
#include "ios/certificate.h"
#include "ios/keyring.h"
#include "ios/sha.h"
#include "ios/iosc.h"
#include "ios/messageQueue.h"
#include "ios/process.h"

typedef int (*ThreadFunc)(void* arg);

s32 OSCreateThread(ThreadFunc main, void* arg, u32* stack_top, u32 stacksize, s32 priority, u32 detached);
s32 OSJoinThread(s32 threadId, int* returnedValue);
s32 OSStopThread(s32 threadid, int returnValue);
s32 OSGetThreadId(void);
s32 OSGetProcessId(void);
s32 OSStartThread(s32 threadid);
s32 OSSuspendThread(s32 threadid);
void OSYieldThread(void);
s32 OSGetThreadPriority(s32 threadid);
s32 OSSetThreadPriority(s32 threadid, s32 priority);
s32 OSCreateMessageQueue(void* ptr, u32 size);
s32 OSDestroyMessageQueue(s32 queueid);
s32 OSSendMessage(s32 queueid, void* message, MessageQueueFlags flags);
s32 OSJamMessage(s32 queueid, void* message, MessageQueueFlags flags);
s32 OSReceiveMessage(s32 queueid, void* message, MessageQueueFlags flags);
s32 OSRegisterEventHandler(u8 device, s32 queueid, void* message);
s32 OSUnregisterEventHandler(u8 device);
s32 OSCreateTimer(u32 delayUs, u32 periodUs, const s32 queueid, void* message);
s32 OSDestroyTimer(s32 timerId);
s32 OSStopTimer(s32 timerId);
s32 OSRestartTimer(s32 timerId, u32 timeUs, u32 repeatTimeUs);
u32 OSGetTimerValue(void);
s32 OSCreateHeap(void* ptr, u32 size);
s32 OSDestroyHeap(s32 heapid);
void* OSAllocateMemory(s32 heapid, u32 size);
void* OSAlignedAllocateMemory(s32 heapid, u32 size, u32 align);
s32 OSFreeMemory(s32 heapid, void* ptr);
s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid);
s32 OSOpenFD(const char* path, int mode);
s32 OSCloseFD(s32 fd);
s32 OSReadFD(s32 fd, void* buf, u32 len);
s32 OSWriteFD(s32 fd, const void* buf, u32 len);
s32 OSSeekFD(s32 fd, s32 offset, s32 origin);
s32 OSIoctlFD(s32 fd, u32 requestId, void* inputBuffer, u32 inputBufferLength, void* outputBuffer, u32 outputBufferLength);
s32 OSIoctlvFD(s32 fd, u32 requestId, u32 vectorInputCount, u32 vectorIOCount, IoctlvMessageData* vectors);
s32 OSOpenFDAsync(const char* path, s32 mode, s32 messageQueueId, IpcMessage* message);
s32 OSCloseFDAsync(s32 fd, s32 messageQueueId, IpcMessage* message);
s32 OSReadFDAsync(s32 fd, void* buf, u32 len, s32 messageQueueId, IpcMessage* message);
s32 OSWriteFDAsync(s32 fd, const void* buf, u32 len, s32 messageQueueId, IpcMessage* message);
s32 OSSeekFDAsync(s32 fd, s32 offset, s32 origin, s32 messageQueueId, IpcMessage* message);
s32 OSIoctlFDAsync(s32 fd, u32 requestId, void* inputBuffer, u32 inputBufferLength, void* outputBuffer,
                   u32 outputBufferLength, s32 messageQueueId, IpcMessage* message);
s32 OSIoctlvFDAsync(s32 fd, u32 requestId, u32 vectorInputCount, u32 vectorIOCount,
                    IoctlvMessageData* vectors, s32 messageQueueId, IpcMessage* message);
s32 OSResourceReply(IpcMessage* message, s32 requestReturnValue);
u32 OSGetUID(void);
s32 OSSetUID(u32 pid, u32 uid);
u16 OSGetGID(void);
s32 OSSetGID(u32 pid, u16 gid);
void OSAhbFlushFrom(AHBDEV type);
void OSAhbFlushTo(AHBDEV type);
s32 OSClearAndEnableIPCInterrupt(void);
s32 OSClearAndEnableDIInterrupt(void);
s32 OSClearAndEnableSDInterrupt(u8 sdio);
s32 OSClearAndEnableEvent(u32 event);

void OSDCInvalidateRange(const void* start, u32 size);
void OSDCFlushRange(const void* start, u32 size);
u32 OSGetGDDRVendorCode(void);
u32 OSGetHollywoodId(void);
u32 OSGetIosVersion(void);
u32 OSVirtualToPhysical(u32 virtualAddress);

u32 OSGetCoreClock(void);
s32 OSLaunchModule(const char* path);
s32 OSLoadBinary(const char* path);
s32 OSLoadKernel(const char* path, s32 suspendBroadway, u32 version);
s32 OSLaunchKernel(const void* image, u32 version);
s32 OSGetKernelFlavor(s16* type, s16* unk);
s32 OSGetSecondKernelFlavor(u32* type, u16* unk);
void OSOutputDebugPort(u8 value);

// Only for DI: the hardware of the disc drive
s32 OSAssertDiReset(void);
s32 OSDeassertDiReset(void);
bool OSIsDiResetAsserted(void);
s32 OSSetDiSpinup(bool isEnabled);
s32 OSSetDvdReadDisable(bool isDisabled);
bool OSGetDvdReadDisable(void);
s32 OSSetEnableAhbPi2Di(bool isEnabled);
bool OSGetEnableAhbPi2Di(void);

// Only for ES: what the ppc can use directly, which devices it can open and the priorities of the other modules
s32 OSSetAhbProtection(bool ppcHasAccess);
s32 OSSetIpcAccessRights(const u8* rights);
s32 OSSetProcessPriorities(const ProcessPriority* priorities, u32 count);
s32 OSGetProcessPriorities(ProcessPriority* priorities, u32 count);
s32 OSSetIosVersion(u32 version);

// IOSC Crypto syscalls
s32 OSIOSCCreateObject(u32* keyHandle, u32 type, u32 subtype);
s32 OSIOSCDeleteObject(u32 keyHandle);
s32 OSIOSCImportSecretKey(u32 importedHandle, u32 verifyHandle, u32 decryptHandle, IOSCSecretKeySecurity flag,
                          const u8* signBuffer, const u8* ivData, const u8* keyBuffer);
s32 OSIOSCComputeSharedKey(u32 privateKeyHandle, u32 publicKeyHandle, u32 sharedKeyHandle);
s32 OSSetIOSCData(u32 keyHandle, u32 value);
s32 OSGetIOSCData(u32 keyHandle, u32* value);
s32 OSIOSCGetKeySize(u32* keySize, u32 keyHandle);
s32 OSIOSCGetSignatureSize(u32* signatureSize, u32 keyHandle);
s32 OSIOSCImportPublicKey(const void* keyData, const void* metadata, u32 keyHandle);
s32 OSIOSCExportPublicKey(void* keyData, void* exponent, u32 keyHandle);
s32 OSIOSCEncrypt(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData);
s32 OSIOSCEncryptAsync(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData,
                       s32 messageQueueId, IpcMessage* message);
s32 OSIOSCDecrypt(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData);
s32 OSIOSCDecryptAsync(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData,
                       s32 messageQueueId, IpcMessage* message);
s32 OSIOSCGenerateBlockMAC(IOSCHashContext* context, const void* inputData, u32 inputSize, const void* customData,
                           u32 customDataSize, u32 keyHandle, HMacCommandType hmacCommand, void* signData);
s32 OSIOSCGenerateBlockMACAsync(IOSCHashContext* context, const void* inputData, u32 inputSize, const void* customData,
                                u32 customDataSize, u32 keyHandle, HMacCommandType hmacCommand,
                                void* signData, s32 messageQueueId, IpcMessage* message);

s32 OSIOSCGenerateHash(IOSCHashContext* context, const void* inputData, u32 inputSize, u32 chain_flag, void* digest);
s32 OSIOSCGenerateHashAsync(IOSCHashContext* context, const void* inputData, u32 inputSize, u32 chain_flag,
                            void* digest, s32 messageQueueId, IpcMessage* message);

// The hash is a FinalShaHash, the size of the signature depends on the key (see OSIOSCGetSignatureSize)
s32 OSIOSCVerifyPublicKeySign(const void* hash, u32 hashSize, u32 publicKeyHandle, const void* signature);
s32 OSIOSCGeneratePublicKeySign(const void* hash, u32 hashSize, u32 privateKeyHandle, void* signature);
s32 OSIOSCGenerateRandom(void* data, u32 size);
s32 OSIOSCGenerateKey(u32 keyHandle);
// The certificate has to be 0x40 aligned
s32 OSIOSCImportCertificate(const void* certificate, u32 signerHandle, u32 publicKeyHandle);
s32 OSIOSCGetDeviceCertificate(ECCCert* certificate);
// The name is a buffer of 0x40 bytes
s32 OSIOSCGenerateCertificate(u32 privateKeyHandle, const char* name, ECCCert* certificate);
s32 OSIOSCSetOwnership(u32 keyHandle, u32 owners);
s32 OSIOSCGetOwnership(u32 keyHandle, u32* owners);

// Only for DI: checks the decrypted data of a cluster of a disc. Wrong data stops the console
s32 OSIOSCCheckDiHashes(void* data, const DiscClusterHashes* hashes, u32 h1Index, u32 h2Index, const FinalShaHash h3);

// Special IOS syscall to print something to debug device
void OSPrintk(const char* str);

#pragma GCC pop_options
