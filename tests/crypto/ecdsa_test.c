/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ecdsa test - keys and signatures on sect233r1

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>

#include "crypto/iosc_ecdsa.h"
#include "runtime/test.h"

typedef struct
{
	ECCPrivateKey Private;
	u8 X[UINT233_NUM_BYTES];
	u8 Y[UINT233_NUM_BYTES];
} KeyVector;

typedef struct
{
	FinalShaHash Hash;
	ECCPrivateKey Private;
	ECCPrivateKey Nonce;
	u8 X[UINT233_NUM_BYTES];
	u8 Y[UINT233_NUM_BYTES];
	u8 R[UINT233_NUM_BYTES];
	u8 S[UINT233_NUM_BYTES];
} SignatureVector;

#include "ecdsa_vectors.h"

static const u8 Order[UINT233_NUM_BYTES] = {
	0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x13, 0xE9, 0x74, 0xE7, 0x2F, 0x8A, 0x69, 0x22, 0x03, 0x1D, 0x26, 0x03, 0xCF, 0xE0, 0xD7,
};

static void TestPublicKeys(void)
{
	for (u32 index = 0; index < ARRAY_LENGTH(KeyVectors); index++)
	{
		const KeyVector* vector = &KeyVectors[index];
		ECCPublicKey key;
		ECC_ComputePublicKey(vector->Private, &key);
		CHECK_BYTES(key.X, vector->X, sizeof(key.X));
		CHECK_BYTES(key.Y, vector->Y, sizeof(key.Y));
	}
}

static void TestSignatures(void)
{
	for (u32 index = 0; index < ARRAY_LENGTH(SignatureVectors); index++)
	{
		const SignatureVector* vector = &SignatureVectors[index];
		ECCSignature signature;
		ECCPublicKey key;

		memcpy(key.X, vector->X, sizeof(key.X));
		memcpy(key.Y, vector->Y, sizeof(key.Y));
		CHECK(ECDSA_SignHash(vector->Hash, vector->Private, vector->Nonce, &signature));
		CHECK_BYTES(signature.R, vector->R, sizeof(signature.R));
		CHECK_BYTES(signature.S, vector->S, sizeof(signature.S));
		CHECK(ECDSA_VerifyHash(vector->Hash, &key, &signature));
	}
}

static void TestBadSignatures(void)
{
	const SignatureVector* vector = &SignatureVectors[0];
	FinalShaHash hash;
	ECCPublicKey key;
	ECCSignature good;
	ECCSignature bad;

	memcpy(hash, vector->Hash, sizeof(hash));
	memcpy(key.X, vector->X, sizeof(key.X));
	memcpy(key.Y, vector->Y, sizeof(key.Y));
	memcpy(good.R, vector->R, sizeof(good.R));
	memcpy(good.S, vector->S, sizeof(good.S));

	hash[4] ^= 1;
	CHECK(!ECDSA_VerifyHash(hash, &key, &good));
	hash[4] ^= 1;
	key.X[29] ^= 1;
	CHECK(!ECDSA_VerifyHash(hash, &key, &good));
	key.X[29] ^= 1;
	bad = good;
	bad.R[29] ^= 1;
	CHECK(!ECDSA_VerifyHash(hash, &key, &bad));
	bad = good;
	bad.S[1] ^= 1;
	CHECK(!ECDSA_VerifyHash(hash, &key, &bad));

	// r and s have to be from 1 to n - 1. An all zero signature was accepted by old versions
	bad = good;
	memset(bad.R, 0, sizeof(bad.R));
	CHECK(!ECDSA_VerifyHash(hash, &key, &bad));
	memset(bad.S, 0, sizeof(bad.S));
	CHECK(!ECDSA_VerifyHash(hash, &key, &bad));
	bad = good;
	memcpy(bad.S, Order, sizeof(bad.S));
	CHECK(!ECDSA_VerifyHash(hash, &key, &bad));
	bad = good;
	memcpy(bad.R, Order, sizeof(bad.R));
	CHECK(!ECDSA_VerifyHash(hash, &key, &bad));

	// s + n is the same number modulo n, but only one of them is the signature
	bad = good;
	u32 carry = 0;
	for (u32 index = sizeof(bad.S); index-- > 0;)
	{
		carry += (u32)bad.S[index] + Order[index];
		bad.S[index] = (u8)carry;
		carry >>= 8;
	}
	CHECK(!ECDSA_VerifyHash(hash, &key, &bad));

	// a key that is not a point has to be handled too, the result only has to be false
	memset(&key, 0, sizeof(key));
	CHECK(!ECDSA_VerifyHash(hash, &key, &good));
	memset(&key, 0xFF, sizeof(key));
	CHECK(!ECDSA_VerifyHash(hash, &key, &good));

	// a nonce of 0 gives r = 0
	const ECCPrivateKey zero = { 0 };
	CHECK(!ECDSA_SignHash(hash, vector->Private, zero, &bad));
	CHECK(!ECDSA_SignHash(hash, vector->Private, Order, &bad));
}

static void TestStackUse(void)
{
	const SignatureVector* vector = &SignatureVectors[0];
	ECCSignature signature;
	ECCPublicKey key;

	ECC_ComputePublicKey(vector->Private, &key);
	TestResetStackUse();
	ECDSA_SignHash(vector->Hash, vector->Private, vector->Nonce, &signature);
	const u32 sign = TestGetStackUse();
	TestResetStackUse();
	ECDSA_VerifyHash(vector->Hash, &key, &signature);
	const u32 verify = TestGetStackUse();

	// the stack of iosc is 0x1000 bytes, the syscall and the interrupt handlers need a part of it
	TestPrint("ecdsa: stack use is %u bytes to sign, %u to verify\n", sign, verify);
	CHECK(sign < 0xC00);
	CHECK(verify < 0xC00);
}

int main(void)
{
	TestPublicKeys();
	TestSignatures();
	TestBadSignatures();
	TestStackUse();
	return TestFinish("ecdsa");
}
