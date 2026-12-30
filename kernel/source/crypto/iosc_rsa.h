/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_rsa - RSA signature verification

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/sha.h>

#define RSA_2048_SIZE     0x100
#define RSA_4096_SIZE     0x200
#define RSA_EXPONENT_SIZE 4

// the RSA-4096 key that every certificate chain ends at, used for RSA4096_ROOTKEY
extern const u8 RootKeyModulus[RSA_4096_SIZE];
extern const u8 RootKeyExponent[RSA_EXPONENT_SIZE];

// checks a PKCS#1 v1.5 signature of a SHA-1 hash. All numbers are big-endian, the modulus and the signature are size bytes.
// Trailing zero bytes of the exponent are ignored, 01 00 01 00 and 00 01 00 01 are both 65537
bool RSA_VerifyHash(const FinalShaHash hash, const u8* modulus, const u8 exponent[RSA_EXPONENT_SIZE],
                    const u8* signature, u32 size);
