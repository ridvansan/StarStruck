/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	bigint test - modular arithmetic against python integers

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>

#include "crypto/bigint.h"
#include "runtime/test.h"

typedef u32 Number[BIGINT_MAX_WORDS];

typedef struct
{
	u32 Words;
	Number Modulus;
	Number A;
	Number B;
	u32 Exponent;
	Number Reduced;
	Number Sum;
	Number Product;
	Number Power;
} BigIntVector;

typedef struct
{
	u32 Words;
	Number Modulus;
	Number Value;
	Number Inverse;
} InvertVector;

#include "bigint_vectors.h"

static BigIntModulus Modulus;

static void TestArithmetic(void)
{
	static Number result;

	for (u32 index = 0; index < ARRAY_LENGTH(BigIntVectors); index++)
	{
		const BigIntVector* vector = &BigIntVectors[index];
		const u32 size = vector->Words * sizeof(u32);

		CHECK(BigIntSetModulus(&Modulus, vector->Modulus, vector->Words));
		BigIntModReduce(result, vector->A, &Modulus);
		CHECK_BYTES(result, vector->Reduced, size);
		BigIntModAdd(result, vector->A, vector->B, &Modulus);
		CHECK_BYTES(result, vector->Sum, size);
		BigIntModMultiply(result, vector->A, vector->B, &Modulus);
		CHECK_BYTES(result, vector->Product, size);
		BigIntModExponentiate(result, vector->A, &vector->Exponent, 1, &Modulus);
		CHECK_BYTES(result, vector->Power, size);

		// the result can be one of the inputs
		memcpy(result, vector->B, size);
		BigIntModMultiply(result, vector->A, result, &Modulus);
		CHECK_BYTES(result, vector->Product, size);
		memcpy(result, vector->B, size);
		BigIntModAdd(result, vector->A, result, &Modulus);
		CHECK_BYTES(result, vector->Sum, size);
	}
}

static void TestInvert(void)
{
	Number result;

	for (u32 index = 0; index < ARRAY_LENGTH(InvertVectors); index++)
	{
		const InvertVector* vector = &InvertVectors[index];
		CHECK(BigIntSetModulus(&Modulus, vector->Modulus, vector->Words));
		BigIntModInvert(result, vector->Value, &Modulus);
		CHECK_BYTES(result, vector->Inverse, vector->Words * sizeof(u32));
	}
}

static void TestCompare(void)
{
	const u32 low[2] = { 0xFFFFFFFF, 1 };
	const u32 high[2] = { 0, 2 };
	const u32 zero[2] = { 0, 0 };

	CHECK_EQUAL(BigIntCompare(low, high, 2), -1);
	CHECK_EQUAL(BigIntCompare(high, low, 2), 1);
	CHECK_EQUAL(BigIntCompare(low, low, 2), 0);
	CHECK(BigIntIsZero(zero, 2));
	CHECK(BigIntIsZero(high, 1));
	CHECK(!BigIntIsZero(high, 2));
	// an even modulus can not be used
	CHECK(!BigIntSetModulus(&Modulus, high, 2));
	CHECK(!BigIntSetModulus(&Modulus, zero, 2));
}

int main(void)
{
	TestCompare();
	TestArithmetic();
	TestInvert();
	return TestFinish("bigint");
}
