/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	bigint - modular arithmetic on big numbers, used by RSA and ECDSA

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>

#include "crypto/bigint.h"

#define WORD_BITS 32

static const u32 One[BIGINT_MAX_WORDS] = { 1 };

bool BigIntIsZero(const u32* value, u32 words)
{
	u32 bits = 0;
	for (u32 index = 0; index < words; index++) bits |= value[index];
	return bits == 0;
}

s32 BigIntCompare(const u32* a, const u32* b, u32 words)
{
	for (u32 index = words; index-- > 0;)
	{
		if (a[index] != b[index])
			return a[index] > b[index] ? 1 : -1;
	}

	return 0;
}

// value -= other, returns the borrow
static u32 SubtractInPlace(u32* value, const u32* other, u32 words)
{
	u32 borrow = 0;
	for (u32 index = 0; index < words; index++)
	{
		const u64 difference = (u64)value[index] - other[index] - borrow;
		value[index] = (u32)difference;
		borrow = (u32)(difference >> WORD_BITS) & 1;
	}

	return borrow;
}

// value *= 2, returns the bit that is shifted out
static u32 DoubleInPlace(u32* value, u32 words)
{
	u32 carry = 0;
	for (u32 index = 0; index < words; index++)
	{
		const u32 word = value[index];
		value[index] = word << 1 | carry;
		carry = word >> (WORD_BITS - 1);
	}

	return carry;
}

// value += number * factor, returns the word that is carried out.
// This is where RSA spends its time. Thumb has no 32x32=64 bit multiply and would call a libgcc function for every word.
// Without noinline gcc puts this into its thumb caller
__attribute__((target("arm"), noinline)) static u32 MultiplyAccumulate(u32* value, const u32* number, u32 factor, u32 words)
{
	u32 carry = 0;
	for (u32 index = 0; index < words; index++)
	{
		const u64 sum = (u64)number[index] * factor + value[index] + carry;
		value[index] = (u32)sum;
		carry = (u32)(sum >> WORD_BITS);
	}

	return carry;
}

// out = a * b / 2^(32 * words) mod modulus (montgomery multiplication). Every round adds a multiple of the modulus that clears the
// lowest word, so the division is just dropping these words. At least one of a and b has to be below the modulus
static void MultiplyReduced(u32* out, const u32* a, const u32* b, const BigIntModulus* modulus)
{
	static u32 product[BIGINT_MAX_WORDS * 2];
	const u32 words = modulus->Words;
	u32* const result = &product[words];
	u32 overflow = 0;

	memset(product, 0, words * sizeof(u32));
	for (u32 index = 0; index < words; index++)
	{
		u64 top = (u64)overflow + MultiplyAccumulate(&product[index], a, b[index], words);
		const u32 factor = product[index] * modulus->NegativeInverse;
		top += MultiplyAccumulate(&product[index], modulus->Value, factor, words);
		result[index] = (u32)top;
		overflow = (u32)(top >> WORD_BITS);
	}

	// the result is below 2 * modulus
	if (overflow != 0 || BigIntCompare(result, modulus->Value, words) >= 0)
		SubtractInPlace(result, modulus->Value, words);

	memcpy(out, result, words * sizeof(u32));
}

bool BigIntSetModulus(BigIntModulus* modulus, const u32* value, u32 words)
{
	if ((value[0] & 1) == 0)
		return false;

	modulus->Value = value;
	modulus->Words = words;

	// newton's method: an odd number is its own inverse mod 2^3, every step doubles the number of correct bits
	u32 inverse = value[0];
	for (u32 bits = 3; bits < WORD_BITS; bits *= 2) inverse *= 2 - value[0] * inverse;
	modulus->NegativeInverse = 0 - inverse;

	// 2^(32 * words) is 1 in the scale that MultiplyReduced works in. Start with the highest bit of the modulus and double it until it
	// is 2^step in that scale, then square it until it is 2^(32 * words)
	const u32 radixBits = words * WORD_BITS;
	const u32 squareCount = (u32)__builtin_ctz(radixBits);
	const u32 step = radixBits >> squareCount;
	u32 topBit = radixBits - 1;
	while ((value[topBit / WORD_BITS] >> (topBit % WORD_BITS) & 1) == 0) topBit--;

	u32* const square = modulus->RadixSquared;
	memset(square, 0, words * sizeof(u32));
	square[topBit / WORD_BITS] = 1u << (topBit % WORD_BITS);
	for (u32 bit = topBit; bit < radixBits + step; bit++)
	{
		if (DoubleInPlace(square, words) != 0 || BigIntCompare(square, value, words) >= 0)
			SubtractInPlace(square, value, words);
	}
	for (u32 count = 0; count < squareCount; count++) MultiplyReduced(square, square, square, modulus);

	return true;
}

void BigIntModReduce(u32* out, const u32* value, const BigIntModulus* modulus)
{
	MultiplyReduced(out, value, modulus->RadixSquared, modulus);
	MultiplyReduced(out, out, One, modulus);
}

void BigIntModAdd(u32* out, const u32* a, const u32* b, const BigIntModulus* modulus)
{
	static u32 reduced[BIGINT_MAX_WORDS];
	u32 carry = 0;

	BigIntModReduce(reduced, b, modulus);
	BigIntModReduce(out, a, modulus);
	for (u32 index = 0; index < modulus->Words; index++)
	{
		const u64 sum = (u64)out[index] + reduced[index] + carry;
		out[index] = (u32)sum;
		carry = (u32)(sum >> WORD_BITS);
	}

	if (carry != 0 || BigIntCompare(out, modulus->Value, modulus->Words) >= 0)
		SubtractInPlace(out, modulus->Value, modulus->Words);
}

void BigIntModMultiply(u32* out, const u32* a, const u32* b, const BigIntModulus* modulus)
{
	static u32 scaled[BIGINT_MAX_WORDS];

	// a * 2^(32 * words), the second multiplication divides by it again
	MultiplyReduced(scaled, a, modulus->RadixSquared, modulus);
	MultiplyReduced(out, scaled, b, modulus);
}

void BigIntModExponentiate(u32* out, const u32* base, const u32* exponent, u32 exponentWords, const BigIntModulus* modulus)
{
	static u32 scaledBase[BIGINT_MAX_WORDS];
	static u32 power[BIGINT_MAX_WORDS];
	u32 bit = exponentWords * WORD_BITS;

	MultiplyReduced(scaledBase, base, modulus->RadixSquared, modulus);
	MultiplyReduced(power, One, modulus->RadixSquared, modulus);

	while (bit > 0 && (exponent[(bit - 1) / WORD_BITS] >> ((bit - 1) % WORD_BITS) & 1) == 0) bit--;
	while (bit-- > 0)
	{
		MultiplyReduced(power, power, power, modulus);
		if ((exponent[bit / WORD_BITS] >> (bit % WORD_BITS) & 1) != 0)
			MultiplyReduced(power, power, scaledBase, modulus);
	}

	MultiplyReduced(out, power, One, modulus);
}

void BigIntModInvert(u32* out, const u32* value, const BigIntModulus* modulus)
{
	static const u32 two[BIGINT_MAX_WORDS] = { 2 };
	static u32 exponent[BIGINT_MAX_WORDS];

	// fermat: value^(modulus - 1) = 1, so value^(modulus - 2) is the inverse
	memcpy(exponent, modulus->Value, modulus->Words * sizeof(u32));
	SubtractInPlace(exponent, two, modulus->Words);
	BigIntModExponentiate(out, value, exponent, modulus->Words, modulus);
}
