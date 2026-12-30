/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	signature_cache - remembers the signatures that were already verified

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>

#include "crypto/iosc_rsa.h"
#include "runtime/software_engines.h"
#include "runtime/test.h"

// The tests verify the same certificates hundreds of times and that is slow without the hardware.
// Everything that goes into the result is part of the key, so the result is the same as without the cache

#define MAX_SIGNATURES 64

typedef struct
{
	FinalShaHash Key;
	bool IsValid;
} CachedSignature;

typedef struct
{
	FinalShaHash Hash;
	u8 Modulus[RSA_4096_SIZE];
	u8 Exponent[RSA_EXPONENT_SIZE];
	u8 Signature[RSA_4096_SIZE];
	u32 Size;
} SignatureInput;

bool __real_RSA_VerifyHash(const FinalShaHash hash, const u8* modulus, const u8 exponent[RSA_EXPONENT_SIZE],
                           const u8* signature, u32 size);

bool __wrap_RSA_VerifyHash(const FinalShaHash hash, const u8* modulus, const u8 exponent[RSA_EXPONENT_SIZE],
                           const u8* signature, u32 size)
{
	static CachedSignature signatures[MAX_SIGNATURES];
	static u32 count = 0;
	static SignatureInput input;
	ShaContext context;
	FinalShaHash key;

	memset(&input, 0, sizeof(input));
	memcpy(input.Hash, hash, sizeof(input.Hash));
	memcpy(input.Modulus, modulus, size);
	memcpy(input.Exponent, exponent, sizeof(input.Exponent));
	memcpy(input.Signature, signature, size);
	input.Size = size;
	SoftwareSha1(&context, InitShaState, NULL, 0, key);
	SoftwareSha1(&context, FinalizeShaState, &input, sizeof(input), key);
	for (u32 index = 0; index < count; index++)
	{
		if (memcmp(signatures[index].Key, key, sizeof(key)) == 0)
			return signatures[index].IsValid;
	}

	const bool isValid = __real_RSA_VerifyHash(hash, modulus, exponent, signature, size);
	CHECK(count < MAX_SIGNATURES);
	memcpy(signatures[count].Key, key, sizeof(key));
	signatures[count++].IsValid = isValid;
	return isValid;
}
