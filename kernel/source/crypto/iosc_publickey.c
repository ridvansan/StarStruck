/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_publickey - keys and signatures of the keyring

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/keyring.h>
#include <string.h>

#include "crypto/iosc_ecdsa.h"
#include "crypto/iosc_prng.h"
#include "crypto/iosc_publickey.h"
#include "crypto/iosc_rsa.h"
#include "crypto/keyring.h"

s32 ImportPublicKey(const void* keyData, const void* metadata, u32 keyHandle)
{
	KeyType keyType = PrivateKey;
	KeySubtype keySubtype = AES_128;
	u32 keySize = 0;

	/* must be a custom slot and not the reserved RSA root key; otherwise deny access early */
	if (keyHandle < KEYRING_CUSTOM_START_INDEX || keyHandle == RSA4096_ROOTKEY)
		return IOSC_EACCES;

	/* determine the stored type/subtype for this handle */
	Keyring_GetKeyTypes(keyHandle, &keyType, &keySubtype);
	if (keyType != PublicKey)
		return IOSC_INVALID_OBJTYPE;

	s32 ret = Keyring_FindKeySize(&keySize, keyHandle);
	if (ret != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	ret = Keyring_SetKey(keyHandle, keyData, keySize);
	if (ret != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	/* only accept RSA public keys here (2048 or 4096) */
	if (keySubtype != RSA_2048 && keySubtype != RSA_4096)
		return IPC_SUCCESS;

	ret = Keyring_SetKeyMetadata(keyHandle, metadata);
	if (ret != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	return IPC_SUCCESS;
}

s32 ExportPublicKey(void* keyData, void* exponent, u32 keyHandle)
{
	KeyType keyType = PrivateKey;
	KeySubtype keySubtype = AES_128;
	u32 keySize = 0;

	if (keyHandle < KEYRING_CUSTOM_START_INDEX || keyHandle == RSA4096_ROOTKEY)
		return IOSC_EACCES;

	// a key that also has a private part does not leave the keyring
	Keyring_GetKeyTypes(keyHandle, &keyType, &keySubtype);
	if (keyType != PublicKey)
		return IOSC_INVALID_OBJTYPE;

	if (Keyring_FindKeySize(&keySize, keyHandle) != IPC_SUCCESS || Keyring_GetKey(keyHandle, keyData, keySize) != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	if (exponent == NULL || (keySubtype != RSA_2048 && keySubtype != RSA_4096))
		return IPC_SUCCESS;

	return Keyring_GetKeyMetadata(keyHandle, exponent) == IPC_SUCCESS ? IPC_SUCCESS : IOSC_FAIL_INTERNAL;
}

static bool IsEccPrivateKey(KeyType keyType, KeySubtype keySubtype)
{
	return (keyType == PrivateKey || keyType == PublicAndPrivateKey) && keySubtype == ECC_233;
}

s32 GeneratePrivateKey(u32 keyHandle)
{
	KeyType keyType = PrivateKey;
	KeySubtype keySubtype = AES_128;
	ECCPublicAndPrivateKey key;
	u32 keySize = 0;

	if (keyHandle < KEYRING_CUSTOM_START_INDEX || keyHandle == RSA4096_ROOTKEY)
		return IOSC_EACCES;

	Keyring_GetKeyTypes(keyHandle, &keyType, &keySubtype);
	if (keyType != PrivateKey && keyType != PublicAndPrivateKey)
		return IOSC_INVALID_OBJTYPE;

	if (Keyring_FindKeySize(&keySize, keyHandle) != IPC_SUCCESS)
		return IOSC_INVALID_OBJTYPE;

	// only iosc knows this key, so it can only be exported when it is encrypted
	s32 ret = Keyring_SetKeyZeroesIfAnyPrivate(keyHandle, 2);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = GenerateRandomBytes(&key.Private, keyType == PublicAndPrivateKey ? sizeof(ECCPrivateKey) : keySize);
	if (ret != IPC_SUCCESS)
		return ret;

	if (keyType == PublicAndPrivateKey)
	{
		// the numbers of the curve have 233 bits
		key.Private[0] &= 1;
		ECC_ComputePublicKey(key.Private, &key.Public);
	}

	if (Keyring_SetKey(keyHandle, &key, keySize) != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	return IPC_SUCCESS;
}

s32 GetEccPublicKey(u32 keyHandle, ECCPublicKey* publicKey)
{
	KeyType keyType = PrivateKey;
	KeySubtype keySubtype = AES_128;
	ECCPublicAndPrivateKey key;

	Keyring_GetKeyTypes(keyHandle, &keyType, &keySubtype);
	if (keySubtype != ECC_233)
		return IOSC_INVALID_OBJTYPE;

	switch (keyType)
	{
		case PublicKey:
			return Keyring_GetKey(keyHandle, publicKey, sizeof(ECCPublicKey)) == IPC_SUCCESS ? IPC_SUCCESS : IOSC_FAIL_INTERNAL;
		case PublicAndPrivateKey:
			if (Keyring_GetKey(keyHandle, &key, sizeof(key)) != IPC_SUCCESS)
				return IOSC_FAIL_INTERNAL;
			*publicKey = key.Public;
			return IPC_SUCCESS;
		case PrivateKey:
			if (Keyring_GetKey(keyHandle, &key.Private, sizeof(ECCPrivateKey)) != IPC_SUCCESS)
				return IOSC_FAIL_INTERNAL;
			ECC_ComputePublicKey(key.Private, publicKey);
			return IPC_SUCCESS;
		default:
			return IOSC_INVALID_OBJTYPE;
	}
}

s32 SignHash(const FinalShaHash hash, u32 privateKeyHandle, ECCSignature* signature)
{
	KeyType keyType = PrivateKey;
	KeySubtype keySubtype = AES_128;
	// a key that is both starts with the private key, but the keyring only copies whole keys
	ECCPublicAndPrivateKey key;
	ECCPrivateKey nonce;
	u32 keySize = 0;

	Keyring_GetKeyTypes(privateKeyHandle, &keyType, &keySubtype);
	if (!IsEccPrivateKey(keyType, keySubtype))
		return IOSC_INVALID_OBJTYPE;

	if (Keyring_FindKeySize(&keySize, privateKeyHandle) != IPC_SUCCESS ||
	    Keyring_GetKey(privateKeyHandle, &key, keySize) != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	s32 ret = GenerateRandomBytes(nonce, sizeof(nonce));
	if (ret != IPC_SUCCESS)
		return ret;

	return ECDSA_SignHash(hash, key.Private, nonce, signature) ? IPC_SUCCESS : IOSC_FAIL_INTERNAL;
}

// the key and the exponent of an RSA key, the root key is not in the keyring
static s32 GetRsaKey(u32 keyHandle, u8 modulus[RSA_4096_SIZE], u32 modulusSize, u8 exponent[RSA_EXPONENT_SIZE])
{
	if (keyHandle == RSA4096_ROOTKEY)
	{
		memcpy(modulus, RootKeyModulus, sizeof(RootKeyModulus));
		memcpy(exponent, RootKeyExponent, sizeof(RootKeyExponent));
		return IPC_SUCCESS;
	}

	if (Keyring_GetKey(keyHandle, modulus, modulusSize) != IPC_SUCCESS ||
	    Keyring_GetKeyMetadata(keyHandle, exponent) != IPC_SUCCESS)
		return IOSC_FAIL_INTERNAL;

	return IPC_SUCCESS;
}

s32 VerifyHashSignature(const FinalShaHash hash, u32 publicKeyHandle, const void* signature)
{
	// too big for the stack of iosc
	static u8 modulus[RSA_4096_SIZE];
	u8 exponent[RSA_EXPONENT_SIZE];
	KeyType keyType = PrivateKey;
	KeySubtype keySubtype = AES_128;
	ECCPublicKey eccKey;
	bool valid;
	s32 ret;

	Keyring_GetKeyTypes(publicKeyHandle, &keyType, &keySubtype);
	if (keyType != PublicKey && keyType != PublicAndPrivateKey)
		return IOSC_INVALID_OBJTYPE;

	if (keySubtype == ECC_233)
	{
		ret = GetEccPublicKey(publicKeyHandle, &eccKey);
		if (ret != IPC_SUCCESS)
			return ret;

		valid = ECDSA_VerifyHash(hash, &eccKey, (const ECCSignature*)signature);
	}
	else if (keySubtype == RSA_2048 || keySubtype == RSA_4096)
	{
		const u32 size = keySubtype == RSA_4096 ? RSA_4096_SIZE : RSA_2048_SIZE;
		ret = GetRsaKey(publicKeyHandle, modulus, size, exponent);
		if (ret != IPC_SUCCESS)
			return ret;

		valid = RSA_VerifyHash(hash, modulus, exponent, (const u8*)signature, size);
	}
	else
		return IOSC_INVALID_OBJTYPE;

	return valid ? IPC_SUCCESS : IOSC_FAIL_CHECKVALUE;
}
