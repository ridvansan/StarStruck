/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	rsa test - PKCS#1 v1.5 signatures

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>

#include "crypto/iosc_rsa.h"
#include "runtime/test.h"

typedef struct
{
	bool Valid;
	u8 Signature[RSA_2048_SIZE];
} Rsa2048Vector;

typedef struct
{
	bool Valid;
	u8 Signature[RSA_4096_SIZE];
} Rsa4096Vector;

#include "rsa_vectors.h"

static const u8 Exponent[RSA_EXPONENT_SIZE] = { 0x00, 0x01, 0x00, 0x01 };

static void TestSignatures(void)
{
	for (u32 index = 0; index < ARRAY_LENGTH(Rsa2048Vectors); index++)
		CHECK_EQUAL(RSA_VerifyHash(Rsa2048Hash, Rsa2048Modulus, Exponent, Rsa2048Vectors[index].Signature, RSA_2048_SIZE),
		            Rsa2048Vectors[index].Valid);

	for (u32 index = 0; index < ARRAY_LENGTH(Rsa4096Vectors); index++)
		CHECK_EQUAL(RSA_VerifyHash(Rsa4096Hash, Rsa4096Modulus, Exponent, Rsa4096Vectors[index].Signature, RSA_4096_SIZE),
		            Rsa4096Vectors[index].Valid);
}

static void TestBadInput(void)
{
	static u8 signature[RSA_4096_SIZE];
	const u8 zeroExponent[RSA_EXPONENT_SIZE] = { 0 };
	const u8 otherExponent[RSA_EXPONENT_SIZE] = { 0x00, 0x00, 0x00, 0x03 };

	memcpy(signature, Rsa4096Vectors[0].Signature, sizeof(signature));
	// the root key has its exponent in the first bytes
	CHECK(RSA_VerifyHash(Rsa4096Hash, Rsa4096Modulus, RootKeyExponent, signature, RSA_4096_SIZE));
	CHECK(!RSA_VerifyHash(Rsa4096Hash, Rsa4096Modulus, otherExponent, signature, RSA_4096_SIZE));
	CHECK(!RSA_VerifyHash(Rsa4096Hash, Rsa4096Modulus, zeroExponent, signature, RSA_4096_SIZE));
	CHECK(!RSA_VerifyHash(Rsa4096Hash, RootKeyModulus, Exponent, signature, RSA_4096_SIZE));
	CHECK(!RSA_VerifyHash(Rsa4096Hash, Rsa4096Modulus, Exponent, signature, RSA_4096_SIZE / 4));

	signature[RSA_4096_SIZE - 1] ^= 1;
	CHECK(!RSA_VerifyHash(Rsa4096Hash, Rsa4096Modulus, Exponent, signature, RSA_4096_SIZE));

	// a modulus of 0 has to end as well
	memset(signature, 0, sizeof(signature));
	CHECK(!RSA_VerifyHash(Rsa4096Hash, signature, Exponent, Rsa4096Vectors[0].Signature, RSA_4096_SIZE));
	CHECK(!RSA_VerifyHash(Rsa4096Hash, Rsa4096Modulus, Exponent, signature, RSA_4096_SIZE));
}

static void TestCost(void)
{
	const u32 start = TestGetInstructionCount();
	TestResetStackUse();
	RSA_VerifyHash(Rsa4096Hash, Rsa4096Modulus, Exponent, Rsa4096Vectors[0].Signature, RSA_4096_SIZE);
	const u32 stack = TestGetStackUse();
	const u32 instructions = TestGetInstructionCount() - start;

	TestPrint("rsa: a 4096 bit signature needs %u bytes of stack and %u thousand instructions\n", stack, instructions);
	CHECK(stack < 0x400);
}

int main(void)
{
	TestSignatures();
	TestBadInput();
	TestCost();
	return TestFinish("rsa");
}
