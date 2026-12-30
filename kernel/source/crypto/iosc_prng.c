/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_prng - the random number generator of iosc

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/aes.h>
#include <ios/errno.h>
#include <ios/keyring.h>
#include <string.h>

#include "crypto/iosc_aes.h"
#include "crypto/iosc_prng.h"
#include "crypto/keyring.h"

// what gets encrypted, both for the key and for the random numbers
typedef struct
{
	u8 Zeroes[12];
	u32 Value;
	// the aes engine invalidates whole cache lines, so nothing else can be in the same one
	u8 Padding[16];
} RandomBlock;
CHECK_SIZE(RandomBlock, 0x20);

static RandomBlock Input ALIGNED(0x20);
static RandomBlock Output ALIGNED(0x20);
static u32 InitialVector[4];
static u32 GeneratorKey[4];
static bool HasGeneratorKey = false;
static u32 RandomSeed = 0;
static u32 BlockCounter = 0;

static s32 EncryptBlock(u32 keyHandle, u32 value)
{
	Input = (RandomBlock){ .Value = value };
	return EncryptData(keyHandle, InitialVector, &Input, sizeof(AESBlock), &Output, -1, NULL);
}

static void ResetInitialVector(void)
{
	memset(InitialVector, 0, sizeof(InitialVector));
	*(u8*)InitialVector = 1;
}

// the key is the boot counter, encrypted with the random number that is burned into the console
static s32 CreateGeneratorKey(void)
{
	if (HasGeneratorKey)
		return IPC_SUCCESS;

	ResetInitialVector();
	const s32 ret = EncryptBlock(KEYRING_CONST_OTP_RNG_SEED, RandomSeed);
	if (ret != IPC_SUCCESS)
		return ret;

	memcpy(GeneratorKey, &Output, sizeof(GeneratorKey));
	HasGeneratorKey = true;
	return IPC_SUCCESS;
}

void SetRandomSeed(u32 seed)
{
	RandomSeed = seed;
}

// AES-CBC of a counter that never goes back while the console is on
s32 GenerateRandomBytes(void* out, u32 size)
{
	u32 keyHandle = 0;
	s32 ret = CreateGeneratorKey();
	if (ret != IPC_SUCCESS)
		return ret;

	ret = Keyring_CreateKey(&keyHandle, PrivateKey, AES_128);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = Keyring_SetKey(keyHandle, GeneratorKey, sizeof(GeneratorKey));
	ResetInitialVector();
	for (u32 offset = 0; ret == IPC_SUCCESS && offset < size; offset += sizeof(AESBlock))
	{
		ret = EncryptBlock(keyHandle, ++BlockCounter);
		if (ret == IPC_SUCCESS)
			memcpy((u8*)out + offset, &Output, size - offset < sizeof(AESBlock) ? size - offset : sizeof(AESBlock));
	}

	Keyring_DeleteKey(keyHandle);
	return ret;
}
