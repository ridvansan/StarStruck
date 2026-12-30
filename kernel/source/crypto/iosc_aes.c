/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_aes - sends encryption requests of iosc to the aes engine

	Copyright (C) 2021	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/aes.h>
#include <ios/errno.h>
#include <ios/keyring.h>

#include "crypto/aes.h"
#include "crypto/iosc_aes.h"
#include "crypto/iosc_helpers.h"
#include "crypto/keyring.h"
#include "filedesc/calls_inner.h"
#include "memory/heaps.h"

static s32 SendAesRequest(AESCommandTypes command, u32 keyHandle, void* ivData, const void* inputData,
                          u32 dataSize, void* outputData, s32 messageQueueId, IpcMessage* message)
{
	if (((u32)inputData & 0x1F) != 0 || ((u32)outputData & 0x1F) != 0)
		return IOSC_INVALID_ALIGN;

	void* keyBlob = AllocateOnHeap(KernelHeapId, sizeof(AESBlock));
	if (keyBlob == NULL)
		return IPC_ENOMEM;

	s32 ret = 0;
	IoctlvMessageData* messageData = (IoctlvMessageData*)AllocateOnHeap(KernelHeapId, 0x20);
	if (messageData == NULL)
	{
		ret = IPC_ENOMEM;
		goto _aes_request_error_return;
	}

	u32 keyRingSize = 0;
	ret = Keyring_FindKeySize(&keyRingSize, keyHandle);
	if (ret != 0)
		goto _aes_request_error_return;

	ret = Keyring_GetKey(keyHandle, keyBlob, keyRingSize);
	if (ret != 0)
	{
		ret = IPC_INTERNALFAIL;
		goto _aes_request_error_return;
	}

	messageData->Data = (void*)inputData;
	messageData->Length = dataSize;
	messageData[1].Data = keyBlob;
	messageData[1].Length = sizeof(AESBlock);
	messageData[2].Data = outputData;
	messageData[2].Length = dataSize;
	messageData[3].Data = ivData;
	messageData[3].Length = sizeof(AESBlock);

	ret = messageQueueId == -1 ?
	          DispatchIoctlv(AES_STATIC_FILEDESC, command, 2, 2, messageData) :
	          DispatchIoctlvAsync(AES_STATIC_FILEDESC, command, 2, 2, messageData, messageQueueId, message);

	// On success, aes owns keyBlob and messageData and will free them.
	if (ret == IPC_SUCCESS)
		return IPC_SUCCESS;

_aes_request_error_return:
	if (keyBlob)
		FreeOnHeap(KernelHeapId, keyBlob);

	if (messageData)
		FreeOnHeap(KernelHeapId, messageData);

	return ret;
}

s32 EncryptData(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData,
                s32 messageQueueId, IpcMessage* message)
{
	return SendAesRequest(AES_ENCRYPT, keyHandle, ivData, inputData, dataSize, outputData, messageQueueId, message);
}

s32 DecryptData(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData,
                s32 messageQueueId, IpcMessage* message)
{
	return SendAesRequest(AES_DECRYPT, keyHandle, ivData, inputData, dataSize, outputData, messageQueueId, message);
}
