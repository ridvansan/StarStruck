/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc - ios crypto syscalls

	Copyright (C) 2021	DacoTaco
	Copyright (C) 2023	Jako

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/aes.h>
#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/keyring.h>
#include <string.h>

#include "crypto/aes.h"
#include "crypto/iosc_helpers.h"
#include "crypto/iosc.h"
#include "crypto/iosc_access.h"
#include "crypto/iosc_aes.h"
#include "crypto/iosc_certificate.h"
#include "crypto/iosc_hash.h"
#include "crypto/iosc_ecdh.h"
#include "crypto/iosc_prng.h"
#include "crypto/iosc_publickey.h"
#include "crypto/otp.h"
#include "crypto/keyring.h"
#include "crypto/boot2.h"
#include "crypto/nand.h"
#include "crypto/seeprom.h"
#include "interrupt/irq.h"
#include "filedesc/calls_inner.h"
#include "memory/memory.h"
#include "memory/heaps.h"
#include "messaging/messageQueue.h"
#include "ellipticCurve/uint233.h"

#ifndef MIOS

static u32 IOSC_BOOT2_DummyVersion = 0;
static u32 IOSC_BOOT2_DummyUnk1 = 0;
static u32 IOSC_BOOT2_DummyUnk2 = 0;
static u32 IOSC_NAND_DummyGen = 0;
static u32 IOSC_SEEPROM_DummyPRNGSeed = 0;

typedef struct
{
	u32 val0;
	void* message;
	s32 messageQueueId;
	u32 val3;
} IOSC_InformationHolder;

static IOSC_InformationHolder IOSC_Information;
static u32 TemporaryBuffer[0x80] ALIGNED(0x40) = { 0 };
// provisional size, is located at the end of the kernel section
extern u32 __ioscstack_addr[];
#define IOSC_SafeStackEnd (u32) __ioscstack_addr

static s32 IOSC_BOOT2_UpdateVersion(void);
static s32 IOSC_BOOT2_UpdateUnk1(void);
static s32 IOSC_BOOT2_UpdateUnk2(void);
static s32 IOSC_NAND_UpdateGen(void);
static s32 IOSC_SEEPROM_UpdatePRNGSeed(void);
static s32 IOSC_SEEPROM_GetPRNGSeed(void);

static s32 IOSC_SendEmptyMessageToQueue(const s32 queueId)
{
	s32 ret = SendMessageUnsafe(queueId, NULL, RegisteredEventHandler);
	return ret;
}
static s32 IOSC_DiscardMessageFromQueue(const s32 queueId)
{
	IpcMessage* receivedMessage = NULL;
	s32 ret = ReceiveMessageUnsafe(queueId, (void**)&receivedMessage, None);
	return ret;
}
static s32 IOSC_DeleteCustomKey(u32 keyHandle)
{
	if (keyHandle < KEYRING_CUSTOM_START_INDEX)
		return IOSC_EACCES;

	if (keyHandle == RSA4096_ROOTKEY)
		return IOSC_EACCES;

	if (Keyring_DeleteKey(keyHandle) != IPC_SUCCESS)
		return IOSC_FAIL_ALLOC;

	return IPC_SUCCESS;
}
void IOSC_InitInformation(void)
{
	s32 messageQueueId = CreateMessageQueue(&IOSC_Information.message, 1);
	if (messageQueueId >= 0)
	{
		s32 result = SendMessage(messageQueueId, NULL, RegisteredEventHandler);
		if (result != 0)
		{
			DestroyMessageQueue(messageQueueId);
			messageQueueId = result;
		}
	}
	IOSC_Information.messageQueueId = messageQueueId;
	IOSC_SEEPROM_UpdatePRNGSeed();
	SetRandomSeed((u32)IOSC_SEEPROM_GetPRNGSeed());
	IOSC_Information.val3 = 0;
	IOSC_Information.val0 = 0;
}
s32 IOSC_Init(void)
{
	// bitset of ProcessIDs allowed to access this key
	const u32 HandlesAndOwners[][2] = {
		{ KEYRING_CONST_NG_PRIVATE_KEY, 3 }, { KEYRING_CONST_NG_ID, RSA4096_ROOTKEY },
		{ KEYRING_CONST_NAND_KEY, 5 },       { KEYRING_CONST_NAND_HMAC, 5 },
		{ KEYRING_CONST_OTP_COMMON_KEY, 3 }, { KEYRING_CONST_BOOT2_VERSION, 3 },
		{ KEYRING_CONST_BOOT2_UNK1, 3 },     { KEYRING_CONST_BOOT2_UNK2, 3 },
		{ KEYRING_CONST_NAND_GEN, 5 },       { KEYRING_CONST_OTP_RNG_SEED, 3 },
		{ KEYRING_CONST_SD_PRIVATE_KEY, 3 }, { KEYRING_CONST_EEPROM_COMMON_KEY, 3 },
	};

	const u32 HandlesAndZeroes[][2] = {
		{ KEYRING_CONST_NG_PRIVATE_KEY, 0 },    { KEYRING_CONST_NAND_KEY, 0 },
		{ KEYRING_CONST_NAND_HMAC, 0 },         { KEYRING_CONST_OTP_COMMON_KEY, 0 },
		{ KEYRING_CONST_EEPROM_COMMON_KEY, 0 }, { KEYRING_CONST_OTP_RNG_SEED, 0 },
		{ KEYRING_CONST_SD_PRIVATE_KEY, 0 },
	};

	Keyring_Init();

	s32 ret = IPC_SUCCESS;
	for (u32 i = 0; ret == IPC_SUCCESS && i < ARRAY_LENGTH(HandlesAndZeroes); ++i)
	{
		const u32 handle = HandlesAndZeroes[i][0];
		const u32 zeroes = HandlesAndZeroes[i][1];
		ret = Keyring_SetKeyZeroesIfAnyPrivate(handle, zeroes);
	}

	ret = IPC_SUCCESS;
	for (u32 i = 0; ret == IPC_SUCCESS && i < ARRAY_LENGTH(HandlesAndOwners); ++i)
	{
		const u32 handle = HandlesAndOwners[i][0];
		const u32 owner = HandlesAndOwners[i][1];
		ret = Keyring_SetKeyOwnerProcess(handle, owner);
	}

	return ret;
}

s32 IOSC_BOOT2_GetVersion(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = (s32)IOSC_BOOT2_DummyVersion;
	if (OTP_IsSet())
	{
		ret = BOOT2_GetVersion();
	}
	RestoreInterrupts(cookie);
	return ret;
}
s32 IOSC_BOOT2_GetUnk1(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = (s32)IOSC_BOOT2_DummyUnk1;
	if (OTP_IsSet())
	{
		ret = BOOT2_GetUnk1();
	}
	RestoreInterrupts(cookie);
	return ret;
}
s32 IOSC_BOOT2_GetUnk2(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = (s32)IOSC_BOOT2_DummyUnk1; // not Unk2. yes, this is a bug in IOS 58
	if (OTP_IsSet())
	{
		ret = BOOT2_GetUnk2();
	}
	RestoreInterrupts(cookie);
	return ret;
}
s32 IOSC_NAND_GetGen(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = (s32)IOSC_NAND_DummyGen;
	if (OTP_IsSet())
	{
		ret = NAND_GetGen();
	}
	RestoreInterrupts(cookie);
	return ret;
}
s32 IOSC_SEEPROM_GetPRNGSeed(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = (s32)IOSC_SEEPROM_DummyPRNGSeed;
	if (OTP_IsSet())
	{
		ret = SEEPROM_GetPRNGSeed();
	}
	RestoreInterrupts(cookie);
	return ret;
}

s32 IOSC_BOOT2_UpdateVersion(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = 0;
	if (OTP_IsSet())
	{
		if (BOOT2_GetVersion() + 1 < 0x100)
		{
			ret = BOOT2_UpdateVersion();
		}
		else
		{
			ret = -1;
		}
	}
	else
	{
		IOSC_BOOT2_DummyVersion += 1;
	}
	RestoreInterrupts(cookie);
	return ret;
}
s32 IOSC_BOOT2_UpdateUnk1(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = 0;
	if (OTP_IsSet())
	{
		if (BOOT2_GetUnk1() + 1 < 0x100)
		{
			ret = BOOT2_UpdateUnk1();
		}
		else
		{
			ret = -1;
		}
	}
	else
	{
		IOSC_BOOT2_DummyUnk1 += 1;
	}
	RestoreInterrupts(cookie);
	return ret;
}
s32 IOSC_BOOT2_UpdateUnk2(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = 0;
	if (OTP_IsSet())
	{
		if (BOOT2_GetUnk2() + 1 < 0x100)
		{
			ret = BOOT2_UpdateUnk2();
		}
		else
		{
			ret = -1;
		}
	}
	else
	{
		IOSC_BOOT2_DummyUnk2 += 1;
	}
	RestoreInterrupts(cookie);
	return ret;
}
s32 IOSC_NAND_UpdateGen(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = 0;
	if (OTP_IsSet())
	{
		if (NAND_GetGen() != -2)
		{
			ret = NAND_UpdateGen();
		}
		else
		{
			ret = -1;
		}
	}
	else
	{
		IOSC_NAND_DummyGen += 1;
	}
	RestoreInterrupts(cookie);
	return ret;
}
s32 IOSC_SEEPROM_UpdatePRNGSeed(void)
{
	const u32 cookie = DisableInterrupts();
	s32 ret = 0;
	if (OTP_IsSet())
	{
		ret = SEEPROM_UpdatePRNGSeed();
	}
	else
	{
		IOSC_SEEPROM_DummyPRNGSeed += 1;
	}
	RestoreInterrupts(cookie);
	return ret;
}

#define IOSC_BEGIN_SAFETY_WRAPPER(mainRetVarName, secondaryRetVarName)                   \
	secondaryRetVarName = IOSC_DiscardMessageFromQueue(IOSC_Information.messageQueueId); \
	mainRetVarName = IOSC_EACCES;                                                        \
	if (secondaryRetVarName == IPC_SUCCESS)                                              \
	{                                                                                    \
		IOSC_SwapStack(CurrentThread->DefaultThreadStack, IOSC_SafeStackEnd);

#define IOSC_END_SAFETY_WRAPPER(mainRetVarName, secondaryRetVarName)                     \
	}                                                                                    \
	IOSC_SwapStack(IOSC_SafeStackEnd, CurrentThread->DefaultThreadStack);                \
	secondaryRetVarName = IOSC_SendEmptyMessageToQueue(IOSC_Information.messageQueueId); \
	if (secondaryRetVarName != IPC_SUCCESS && mainRetVarName == IPC_SUCCESS)             \
	{                                                                                    \
		mainRetVarName = IOSC_EACCES;                                                    \
	}

static s32 _IOSC_ImportSecretKeyInner(u32 importedHandle, u32 verifyHandle, u32 decryptHandle, IOSCSecretKeySecurity flag,
                                      const u8* signBuffer, const u8* ivData, const u8* keyBuffer)
{
	// Only custom slots (> 11), not RSA root key, and not the special 0xFFFFFFFF handle
	if (importedHandle < KEYRING_MAX_VALUE || importedHandle == RSA4096_ROOTKEY || importedHandle == (u32)-1)
		return IOSC_EACCES;

	s32 ret = IPC_SUCCESS;
	u32 zeroes = 1;
	if (flag == IOSC_SECRET_ENCRYPTED || flag == IOSC_SECRET_SIGNED_ENCRYPTED)
	{
		u32 decryptKeyZeroes = 0;
		ret = Keyring_GetKeyZeroesIfAnyPrivate(decryptHandle, &decryptKeyZeroes);
		if (ret != 0)
			return ret;
		if (decryptKeyZeroes == 0 || decryptKeyZeroes == 2)
			zeroes = 2;
	}
	ret = Keyring_SetKeyZeroesIfAnyPrivate(importedHandle, zeroes);
	if (ret != IPC_SUCCESS)
		return ret;

	KeyType importedKeyType;
	KeySubtype importedKeySubType;
	Keyring_GetKeyTypes(importedHandle, &importedKeyType, &importedKeySubType);
	if (importedKeyType != PrivateKey)
		return IOSC_INVALID_OBJTYPE;

	u32 importedKeySize = 0;
	if (Keyring_FindKeySize(&importedKeySize, importedHandle) != IPC_SUCCESS)
		return IOSC_INVALID_OBJTYPE;

	// Signature verification
	if (flag == IOSC_SECRET_SIGNED || flag == IOSC_SECRET_SIGNED_ENCRYPTED)
	{
		Keyring_GetKeyTypes(verifyHandle, &importedKeyType, &importedKeySubType);
		if (importedKeyType != PublicKey)
			return IOSC_INVALID_OBJTYPE;

		// For SIGNED_ENCRYPTED, MAC must cover the same padded length that AES will later decrypt.
		//This ensures MAC verification and decryption agree on the payload size.
		if (flag == IOSC_SECRET_SIGNED_ENCRYPTED && (importedKeySize & 0xf) != 0)
			importedKeySize = (importedKeySize + 0x10) & 0xfffffff0;

		IOSCHashContext hmacContext = { 0 };
		u32 computedHmac[5] __attribute__((aligned(0x40))) = { 0 };
		GenerateBlockMAC(&hmacContext, NULL, 0, NULL, 0, verifyHandle, InitHMacState, signBuffer, -1, NULL);
		GenerateBlockMAC(&hmacContext, keyBuffer, importedKeySize, NULL, 0, verifyHandle, FinalizeHmacState,
		                 computedHmac, -1, NULL);
		if (memcmp(computedHmac, signBuffer, sizeof(computedHmac)) != 0)
			return IOSC_FAIL_CHECKVALUE;
	}

	// Decryption
	if (flag == IOSC_SECRET_ENCRYPTED || flag == IOSC_SECRET_SIGNED_ENCRYPTED)
	{
		Keyring_GetKeyTypes(decryptHandle, &importedKeyType, &importedKeySubType);
		if (importedKeyType != PrivateKey || importedKeySubType != AES_128)
			return IOSC_INVALID_OBJTYPE;
		// Use a separate size for AES (must be 16-byte aligned); Keyring_SetKey keeps the original size.
		u32 decryptSize = importedKeySize;
		if ((decryptSize & 0xf) != 0)
			decryptSize = (decryptSize + 0x10) & 0xfffffff0;
		ret = DecryptData(decryptHandle, (void*)ivData, keyBuffer, decryptSize, TemporaryBuffer, -1, NULL);
		if (ret == IPC_SUCCESS)
		{
			ret = Keyring_SetKey(importedHandle, TemporaryBuffer, importedKeySize);
			if (ret != IPC_SUCCESS)
				ret = IOSC_FAIL_INTERNAL;
		}
	}
	else
	{
		ret = Keyring_SetKey(importedHandle, keyBuffer, importedKeySize);
		if (ret != IPC_SUCCESS)
			ret = IOSC_FAIL_INTERNAL;
	}
	return ret;
}

s32 IOSC_ImportSecretKey(u32 importedHandle, u32 verifyHandle, u32 decryptHandle, IOSCSecretKeySecurity flag,
                         const u8* signBuffer, const u8* ivData, const u8* keyBuffer)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		u32 keySize = 0;

		// Caller must own the target key slot, unless invalid value
		if (importedHandle != (u32)-1)
		{
			keyRet = IOSC_CheckCurrentProcessOwnsKey(importedHandle);
			if (keyRet != IPC_SUCCESS)
				break;
		}

		// If SIGNED: verify ownership of verifyHandle, get its signature size, check signBuffer
		if (flag == IOSC_SECRET_SIGNED || flag == IOSC_SECRET_SIGNED_ENCRYPTED)
		{
			if (verifyHandle != (u32)-1)
			{
				keyRet = IOSC_CheckCurrentProcessOwnsKey(verifyHandle);
				if (keyRet != IPC_SUCCESS)
					break;
			}

			ret = Keyring_GetSignatureSize(&keySize, verifyHandle);
			if (ret != IPC_SUCCESS)
				break;

			ret = IOSC_CheckCurrentProcessCanRead(signBuffer, keySize);
			if (ret != IPC_SUCCESS)
				break;
		}

		// Get the byte size of the target key slot
		ret = Keyring_FindKeySize(&keySize, importedHandle);
		if (ret != IPC_SUCCESS)
			break;

		// If ENCRYPTED: verify ownership of decryptHandle, validate ivData, round up key size for AES
		if (flag == IOSC_SECRET_ENCRYPTED || flag == IOSC_SECRET_SIGNED_ENCRYPTED)
		{
			if (decryptHandle != (u32)-1)
			{
				keyRet = IOSC_CheckCurrentProcessOwnsKey(decryptHandle);
				if (keyRet != IPC_SUCCESS)
					break;
			}

			ret = IOSC_CheckCurrentProcessCanReadWrite(ivData, sizeof(AESBlock));
			if (ret != IPC_SUCCESS)
				break;

			// IOS always adds one full AES block before masking (confirmed from assembly: ADD +0x10, BIC 0xF)
			keySize = (keySize + 0x10) & 0xfffffff0;
		}

		// Validate the caller's key data buffer is readable
		ret = IOSC_CheckCurrentProcessCanRead(keyBuffer, keySize);
		if (ret != IPC_SUCCESS)
			break;

		ret = _IOSC_ImportSecretKeyInner(importedHandle, verifyHandle, decryptHandle, flag, signBuffer, ivData, keyBuffer);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

s32 IOSC_ImportPublicKey(const void* keyData, const void* metadata, u32 keyHandle)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		u32 keySize = 0;

		/* Verify caller owns this key (RSA4096_ROOTKEY is allowed inside helper) */
		keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		/* Determine expected key size */
		ret = Keyring_FindKeySize(&keySize, keyHandle);
		if (ret != IPC_SUCCESS)
			break;

		/* Validate key data pointer */
		ret = IOSC_CheckCurrentProcessCanRead(keyData, keySize);
		if (ret != IPC_SUCCESS)
			break;

		/* If metadata pointer provided, validate 4 bytes */
		if (metadata != NULL)
		{
			ret = IOSC_CheckCurrentProcessCanRead(metadata, sizeof(u32));
			if (ret != IPC_SUCCESS)
				break;
		}

		/* Call internal implementation */
		ret = ImportPublicKey(keyData, metadata, keyHandle);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

s32 IOSC_ExportPublicKey(void* keyData, void* exponent, u32 keyHandle)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		u32 keySize = 0;

		keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = Keyring_FindKeySize(&keySize, keyHandle);
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(keyData, keySize);
		if (ret == IPC_SUCCESS && exponent != NULL)
			ret = IOSC_CheckCurrentProcessCanReadWrite(exponent, sizeof(u32));
		if (ret != IPC_SUCCESS)
			break;

		ret = ExportPublicKey(keyData, exponent, keyHandle);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

static s32 _IOSC_ComputeSharedKeyInner(u32 privateKeyHandle, u32 publicKeyHandle, u32 sharedKeyHandle)
{
	if (sharedKeyHandle < KEYRING_MAX_VALUE || sharedKeyHandle == RSA4096_ROOTKEY)
		return IOSC_EACCES;

	u32 zeroes = 0;
	s32 ret = Keyring_GetKeyZeroesIfAnyPrivate(privateKeyHandle, &zeroes);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = Keyring_SetKeyZeroesIfAnyPrivate(sharedKeyHandle, zeroes);
	if (ret != IPC_SUCCESS)
		return ret;

	KeySubtype keySubtype = 0;
	KeyType keyType = 0;
	Keyring_GetKeyTypes(privateKeyHandle, &keyType, &keySubtype);
	if ((keyType != PrivateKey && keyType != PublicAndPrivateKey) || keySubtype != ECC_233)
		return IOSC_INVALID_OBJTYPE;

	Keyring_GetKeyTypes(publicKeyHandle, &keyType, &keySubtype);
	if ((keyType != PublicKey && keyType != PublicAndPrivateKey) || keySubtype != ECC_233)
		return IOSC_INVALID_OBJTYPE;

	Keyring_GetKeyTypes(sharedKeyHandle, &keyType, &keySubtype);
	if (keyType != PrivateKey || keySubtype >= RSA_2048)
		return IOSC_INVALID_OBJTYPE;

	u8 privateKey[0x20];
	if (Keyring_GetKey(privateKeyHandle, privateKey, sizeof(ECCPrivateKey)) != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	u32 publicKeySize = 0;
	if (Keyring_FindKeySize(&publicKeySize, publicKeyHandle) != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	u8 sharedKey[0x20];
	ECCPublicKey publicKey;
	Keyring_GetKeyTypes(publicKeyHandle, &keyType, &keySubtype);
	if (keyType == PublicKey)
	{
		if (Keyring_GetKey(publicKeyHandle, &publicKey, publicKeySize) != IPC_SUCCESS)
			return IOSC_FAIL_INTERNAL;
	}
	else
	{
		if (keyType != PublicAndPrivateKey)
			return IOSC_INVALID_FORMAT;

		ECCPublicAndPrivateKey keys;

		ret = Keyring_GetKey(publicKeyHandle, &keys, publicKeySize);
		memcpy(&publicKey, &keys.Public, sizeof(ECCPublicKey));
		if (ret != IPC_SUCCESS)
			return IOSC_FAIL_INTERNAL;
	}

	u32 sharedKeySize = 0;
	if (Keyring_FindKeySize(&sharedKeySize, sharedKeyHandle) != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	// true when the key is too big for the 20 byte hash
	if (ECDH_ComputeSharedSecretHash(privateKey, &publicKey, sharedKey, sharedKeySize))
		return IOSC_FAIL_INTERNAL;

	if (Keyring_FindKeySize(&publicKeySize, sharedKeyHandle) != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	if (Keyring_SetKey(sharedKeyHandle, sharedKey, publicKeySize) != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	return IPC_SUCCESS;
}

s32 IOSC_ComputeSharedKey(u32 privateKeyHandle, u32 publicKeyHandle, u32 sharedKeyHandle)
{
	s32 ret = IPC_SUCCESS;
	s32 keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		// Caller must own all 3 keys (RSA4096_ROOTKEY is allowed inside the helper)
		keyRet = IOSC_CheckCurrentProcessOwnsKey(privateKeyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		keyRet = IOSC_CheckCurrentProcessOwnsKey(publicKeyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		keyRet = IOSC_CheckCurrentProcessOwnsKey(sharedKeyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = _IOSC_ComputeSharedKeyInner(privateKeyHandle, publicKeyHandle, sharedKeyHandle);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

s32 IOSC_GenerateHashAsync(const IOSCHashContext* context, const void* inputData, const u32 inputSize,
                           const u32 chain_flag, void* digest, const s32 messageQueueId, IpcMessage* message)
{
	s32 ret = CheckMemoryPointer(context, sizeof(IOSCHashContext), 4, CurrentThread->ProcessId, 0);
	if (ret != IPC_SUCCESS)
		return ret;

	if (inputSize != 0)
	{
		ret = CheckMemoryPointer(inputData, inputSize, 3, CurrentThread->ProcessId, 0);
		if (ret != IPC_SUCCESS)
			return ret;
	}

	if (digest != NULL)
	{
		ret = CheckMemoryPointer(digest, 0x14, 4, CurrentThread->ProcessId, 0);
		if (ret != IPC_SUCCESS)
			return ret;
	}

	return GenerateHash(context, inputData, inputSize, chain_flag, digest, messageQueueId, message);
}

s32 IOSC_GenerateHash(const IOSCHashContext* context, const void* inputData, const u32 inputSize,
                      const u32 chain_flag, void* digest)
{
	s32 ret = CheckMemoryPointer(context, sizeof(IOSCHashContext), 4, CurrentThread->ProcessId, 0);
	if (ret != IPC_SUCCESS)
		return ret;

	if (inputSize != 0)
	{
		ret = CheckMemoryPointer(inputData, inputSize, 3, CurrentThread->ProcessId, 0);
		if (ret != IPC_SUCCESS)
			return ret;
	}

	if (digest != NULL)
	{
		ret = CheckMemoryPointer(digest, 0x14, 4, CurrentThread->ProcessId, 0);
		if (ret != IPC_SUCCESS)
			return ret;
	}

	return GenerateHash(context, inputData, inputSize, chain_flag, digest, -1, NULL);
}

// Only for the DI module, the checks of a disc read. The DI module only copies the data of a buffer that is not 32 byte aligned,
// so this can not ask for the 64 bytes that the other hash functions want. The sha engine is documented to need 64 bytes too:
// what it does with 32 has to be tried on a console
s32 IOSC_CheckDiHashes(void* data, const DiscClusterHashes* hashes, u32 h1Index, u32 h2Index, const FinalShaHash h3)
{
	if (CurrentThread->ProcessId != DIId)
		return IOSC_EACCES;

	if ((((u32)data | (u32)hashes) & 0x1F) != 0)
		return IOSC_INVALID_ALIGN;

	// wrong data is overwritten
	s32 ret = IOSC_CheckCurrentProcessCanReadWrite(data, DISC_CLUSTER_DATA_SIZE);
	if (ret == IPC_SUCCESS)
		ret = IOSC_CheckCurrentProcessCanRead(hashes, sizeof(DiscClusterHashes));
	if (ret == IPC_SUCCESS)
		ret = IOSC_CheckCurrentProcessCanRead(h3, sizeof(FinalShaHash));

	return ret == IPC_SUCCESS ? CheckDiscHashes(data, hashes, h1Index, h2Index, h3) : ret;
}

s32 IOSC_CreateObject(u32* keyHandle, KeyType type, KeySubtype subtype)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		ret = IOSC_CheckCurrentProcessCanReadWrite(keyHandle, sizeof(u32));
		if (ret != IPC_SUCCESS)
			break;

		ret = Keyring_CreateKey(keyHandle, type, subtype);
		if (ret != IPC_SUCCESS)
			break;

		ret = Keyring_SetKeyOwnerProcess(*keyHandle, 1 << (CurrentThread->ProcessId & 0xff));
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_DeleteObject(u32 keyHandle)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
	if (keyRet == IPC_SUCCESS)
		ret = IOSC_DeleteCustomKey(keyHandle);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

// Advance a monotonic hardware counter key to the requested value, then update the
// keyring metadata. Only keys of type Other / UNKNOWN2 subtype (counters) are
// accepted; attempting to move a counter backwards returns IOSC_INVALID_VERSION.
static s32 IOSC_SetData_Inner(u32 keyHandle, u32 value)
{
	// NG_ID (handle 1) is explicitly protected from writes
	if (keyHandle == KEYRING_CONST_NG_ID)
		return IOSC_EACCES;

	// Only keys of type Other may have their metadata written
	KeyType keyType = PrivateKey;
	KeySubtype keySubtype = AES_128;
	Keyring_GetKeyTypes(keyHandle, &keyType, &keySubtype);
	if (keyType != Other)
		return IOSC_INVALID_OBJTYPE;

	// Counter-type (UNKNOWN2) keys are monotonic: the new value must be >= current value
	if (keySubtype == UNKNOWN2)
	{
		u32 currentValue = 0;
		Keyring_GetKeyMetadata(keyHandle, &currentValue);
		if (value < currentValue)
			return IOSC_INVALID_VERSION;

		// Select the hardware get/update function pair for this key handle
		s32 (*getFunc)(void);
		s32 (*updateFunc)(void);
		switch (keyHandle)
		{
			case KEYRING_CONST_BOOT2_VERSION:
				getFunc = IOSC_BOOT2_GetVersion;
				updateFunc = IOSC_BOOT2_UpdateVersion;
				break;
			case KEYRING_CONST_BOOT2_UNK1:
				getFunc = IOSC_BOOT2_GetUnk1;
				updateFunc = IOSC_BOOT2_UpdateUnk1;
				break;
			case KEYRING_CONST_BOOT2_UNK2:
				getFunc = IOSC_BOOT2_GetUnk2;
				updateFunc = IOSC_BOOT2_UpdateUnk2;
				break;
			case KEYRING_CONST_NAND_GEN:
				getFunc = IOSC_NAND_GetGen;
				updateFunc = IOSC_NAND_UpdateGen;
				break;
			default:
				return IOSC_FAIL_INTERNAL;
		}

		// Increment the hardware counter one step at a time until it reaches the target
		while ((u32)getFunc() < value)
		{
			s32 ret = updateFunc();
			if (ret != 0)
				return IOSC_FAIL_INTERNAL;
		}
	}

	// Persist the new value into the in-memory keyring metadata
	u32 data = value;
	s32 ret = Keyring_SetKeyMetadata(keyHandle, &data);
	if (ret != 0)
		return IOSC_FAIL_INTERNAL;

	return IPC_SUCCESS;
}

s32 IOSC_SetData(u32 keyHandle, u32 value)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		// Verify the calling process owns this key (RSA4096_ROOTKEY is always allowed)
		keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_SetData_Inner(keyHandle, value);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

s32 IOSC_GetData(u32 keyHandle, u32* value)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		ret = IOSC_CheckCurrentProcessCanReadWrite(value, sizeof(u32));
		if (ret != IPC_SUCCESS)
			break;

		if (keyHandle >= KEYRING_CUSTOM_START_INDEX && keyHandle != RSA4096_ROOTKEY)
		{
			ret = IOSC_EACCES;
			keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
			if (keyRet != IPC_SUCCESS)
				break;
		}

		ret = Keyring_GetKeyMetadataIfOthers(keyHandle, value);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_GetKeySize(u32* keySize, u32 keyHandle)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(keySize, sizeof(u32));
		if (ret != IPC_SUCCESS)
			break;

		ret = Keyring_FindKeySize(keySize, keyHandle);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_GetSignatureSize(u32* signatureSize, u32 keyHandle)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(signatureSize, sizeof(u32));
		if (ret != IPC_SUCCESS)
			break;

		ret = Keyring_GetSignatureSize(signatureSize, keyHandle);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

static inline s32 IOSC_EncryptInner(const u32 keyHandle, void* ivData, const void* inputData, const u32 dataSize,
                                    void* outputData, const s32 messageQueueId, IpcMessage* message)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet);

	do
	{
		keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(outputData, dataSize);
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanRead(inputData, dataSize);
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(ivData, sizeof(AESBlock));
		if (ret != IPC_SUCCESS)
			break;

		ret = EncryptData(keyHandle, ivData, inputData, dataSize, outputData, messageQueueId, message);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
static inline s32 IOSC_DecryptInner(const u32 keyHandle, void* ivData, const void* inputData, const u32 dataSize,
                                    void* outputData, const s32 messageQueueId, IpcMessage* message)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet);

	do
	{
		keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(outputData, dataSize);
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanRead(inputData, dataSize);
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(ivData, sizeof(AESBlock));
		if (ret != IPC_SUCCESS)
			break;

		ret = DecryptData(keyHandle, ivData, inputData, dataSize, outputData, messageQueueId, message);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_Encrypt(const u32 keyHandle, void* ivData, const void* inputData, const u32 dataSize, void* outputData)
{
	return IOSC_EncryptInner(keyHandle, ivData, inputData, dataSize, outputData, -1, NULL);
}
s32 IOSC_EncryptAsync(const u32 keyHandle, void* ivData, const void* inputData, const u32 dataSize,
                      void* outputData, const s32 messageQueueId, IpcMessage* message)
{
	return IOSC_EncryptInner(keyHandle, ivData, inputData, dataSize, outputData, messageQueueId, message);
}
s32 IOSC_Decrypt(const u32 keyHandle, void* ivData, const void* inputData, const u32 dataSize, void* outputData)
{
	return IOSC_DecryptInner(keyHandle, ivData, inputData, dataSize, outputData, -1, NULL);
}
s32 IOSC_DecryptAsync(const u32 keyHandle, void* ivData, const void* inputData, const u32 dataSize,
                      void* outputData, const s32 messageQueueId, IpcMessage* message)
{
	return IOSC_DecryptInner(keyHandle, ivData, inputData, dataSize, outputData, messageQueueId, message);
}

static inline s32 IOSC_GenerateBlockMACInner(const IOSCHashContext* context, const void* inputData,
                                             const u32 inputSize, const void* customData, const u32 customDataSize,
                                             const u32 keyHandle, const HMacCommandType hmacCommand,
                                             const void* signData, const s32 messageQueueId, IpcMessage* message)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet);

	do
	{
		keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(context, sizeof(IOSCHashContext));
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanRead(inputData, inputSize);
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(signData, 0x14);
		if (ret != IPC_SUCCESS)
			break;

		// only checks customData when customDataSize != 0 (Contribute/Finalize pass NULL).
		if (customDataSize != 0)
		{
			ret = IOSC_CheckCurrentProcessCanRead(customData, 4);
			if (ret != IPC_SUCCESS)
				break;
		}

		ret = GenerateBlockMAC(context, inputData, inputSize, customData, customDataSize, keyHandle,
		                       hmacCommand, signData, messageQueueId, message);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_GenerateBlockMACAsync(const IOSCHashContext* context, const void* inputData, const u32 inputSize,
                               const void* customData, const u32 customDataSize, const u32 keyHandle,
                               const HMacCommandType hmacCommand, const void* signData,
                               const s32 messageQueueId, IpcMessage* message)
{
	return IOSC_GenerateBlockMACInner(context, inputData, inputSize, customData, customDataSize, keyHandle,
	                                  hmacCommand, signData, messageQueueId, message);
}
s32 IOSC_GenerateBlockMAC(const IOSCHashContext* context, const void* inputData, const u32 inputSize,
                          const void* customData, const u32 customDataSize, const u32 keyHandle,
                          const HMacCommandType hmacCommand, const void* signData)
{
	return IOSC_GenerateBlockMACInner(context, inputData, inputSize, customData, customDataSize, keyHandle,
	                                  hmacCommand, signData, -1, NULL);
}

s32 IOSC_VerifyPublicKeySign(const void* hash, u32 hashSize, u32 publicKeyHandle, const void* signature)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		u32 signatureSize = 0;

		keyRet = IOSC_CheckCurrentProcessOwnsKey(publicKeyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_INVALID_SIZE;
		if (hashSize != sizeof(FinalShaHash))
			break;

		ret = IOSC_CheckCurrentProcessCanRead(hash, hashSize);
		if (ret != IPC_SUCCESS)
			break;

		ret = Keyring_GetSignatureSize(&signatureSize, publicKeyHandle);
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanRead(signature, signatureSize);
		if (ret != IPC_SUCCESS)
			break;

		ret = VerifyHashSignature(hash, publicKeyHandle, signature);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_GeneratePublicKeySign(const void* hash, u32 hashSize, u32 privateKeyHandle, void* signature)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		ECCSignature result;

		keyRet = IOSC_CheckCurrentProcessOwnsKey(privateKeyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_INVALID_SIZE;
		if (hashSize != sizeof(FinalShaHash))
			break;

		ret = IOSC_CheckCurrentProcessCanRead(hash, hashSize);
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(signature, sizeof(ECCSignature));
		if (ret != IPC_SUCCESS)
			break;

		ret = SignHash(hash, privateKeyHandle, &result);
		if (ret == IPC_SUCCESS)
			memcpy(signature, &result, sizeof(result));
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_GenerateRandom(void* data, u32 size)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	ret = IOSC_CheckCurrentProcessCanReadWrite(data, size);
	if (ret == IPC_SUCCESS)
		ret = GenerateRandomBytes(data, size);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_GenerateKey(u32 keyHandle)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
	if (keyRet == IPC_SUCCESS)
		ret = GeneratePrivateKey(keyHandle);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

s32 IOSC_ImportCertificate(const Certificate* certificate, u32 signerHandle, u32 publicKeyHandle)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		keyRet = IOSC_CheckCurrentProcessOwnsKey(signerHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		keyRet = IOSC_CheckCurrentProcessOwnsKey(publicKeyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = ImportCertificate(certificate, signerHandle, publicKeyHandle);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_GetDeviceCertificate(ECCCert* certificate)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	ret = IOSC_CheckCurrentProcessCanReadWrite(certificate, sizeof(ECCCert));
	if (ret == IPC_SUCCESS)
		ret = CreateDeviceCertificate(certificate);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_GenerateCertificate(u32 privateKeyHandle, const char* name, ECCCert* certificate)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		keyRet = IOSC_CheckCurrentProcessOwnsKey(privateKeyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanRead(name, sizeof(certificate->Header.Name));
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(certificate, sizeof(ECCCert));
		if (ret != IPC_SUCCESS)
			break;

		ret = CreateCertificate(privateKeyHandle, name, certificate);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

// Shares a key with other processes. Only possible while the caller is the only owner, and the caller always stays one.
// The key can not be given to the kernel, ES or FS
s32 IOSC_SetOwnership(u32 keyHandle, u32 owners)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		const u32 caller = 1u << (CurrentThread->ProcessId & 0xff);
		const u32 systemProcesses = 1u << KernelId | 1u << ESId | 1u << FSId;
		u32 currentOwners = 0;

		ret = Keyring_GetKeyOwnerProcess(keyHandle, &currentOwners);
		if (ret != IPC_SUCCESS)
			break;

		ret = IOSC_EACCES;
		if ((currentOwners | caller) != caller)
			break;

		ret = Keyring_SetKeyOwnerProcess(keyHandle, (owners & ~systemProcesses) | caller);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}
s32 IOSC_GetOwnership(u32 keyHandle, u32* owners)
{
	s32 ret = IPC_SUCCESS, keyRet = IPC_SUCCESS;
	IOSC_BEGIN_SAFETY_WRAPPER(ret, keyRet)

	do
	{
		keyRet = IOSC_CheckCurrentProcessOwnsKey(keyHandle);
		if (keyRet != IPC_SUCCESS)
			break;

		ret = IOSC_CheckCurrentProcessCanReadWrite(owners, sizeof(u32));
		if (ret != IPC_SUCCESS)
			break;

		// the root key has no owner, this gives IOSC_EINVAL for it
		ret = Keyring_GetKeyOwnerProcess(keyHandle, owners);
	}
	while (0);

	IOSC_END_SAFETY_WRAPPER(ret, keyRet)
	return ret;
}

#endif
