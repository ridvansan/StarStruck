/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	bigint - modular arithmetic on big numbers, used by RSA and ECDSA

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

// A number is an array of 32 bit words with the least significant word first, the way LoadBigEndianNumber stores it.
// The biggest number is an RSA-4096 modulus
#define BIGINT_MAX_WORDS 128

// an odd modulus and what is needed to multiply modulo it without dividing
typedef struct
{
	const u32* Value;
	u32 Words;
	// -1 / Value mod 2^32
	u32 NegativeInverse;
	// (2^(32 * Words))^2 mod Value
	u32 RadixSquared[BIGINT_MAX_WORDS];
} BigIntModulus;

bool BigIntIsZero(const u32* value, u32 words);
s32 BigIntCompare(const u32* a, const u32* b, u32 words);

// All functions below use static scratch buffers and are not reentrant, iosc only runs one syscall at a time.
// Inputs can be any number of modulus->Words words, results are always below the modulus and may alias the inputs

// prepares a modulus. value has to stay valid, returns false when it is even
bool BigIntSetModulus(BigIntModulus* modulus, const u32* value, u32 words);
void BigIntModReduce(u32* out, const u32* value, const BigIntModulus* modulus);
void BigIntModAdd(u32* out, const u32* a, const u32* b, const BigIntModulus* modulus);
void BigIntModMultiply(u32* out, const u32* a, const u32* b, const BigIntModulus* modulus);
void BigIntModExponentiate(u32* out, const u32* base, const u32* exponent, u32 exponentWords,
                           const BigIntModulus* modulus);
// out = 1 / value, the modulus has to be a prime above 2. 0 gives 0
void BigIntModInvert(u32* out, const u32* value, const BigIntModulus* modulus);
