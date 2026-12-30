/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_aes - sends encryption requests of iosc to the aes engine

	Copyright (C) 2021	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>

// AES-128-CBC with a key of the keyring. The IV is replaced by the last encrypted block, so requests can be chained.
// inputData and outputData have to be 0x20 aligned. messageQueueId is -1 to wait for the result
s32 EncryptData(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData,
                s32 messageQueueId, IpcMessage* message);
s32 DecryptData(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData,
                s32 messageQueueId, IpcMessage* message);
