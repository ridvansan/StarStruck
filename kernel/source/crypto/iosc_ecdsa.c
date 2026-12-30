/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_ecdsa - elliptic curve signatures on sect233r1

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include "crypto/bigint.h"
#include "crypto/iosc_ecdsa.h"
#include "crypto/iosc_sect233r1.h"
#include "crypto/ellipticCurve/bigint_convert.h"
#include "crypto/ellipticCurve/curvePoint.h"
#include "crypto/ellipticCurve/uint233.h"

// The curve code has numbers with the most significant word first, bigint with the least significant word first.
// A Scalar is a number modulo the order of the generator, in the order of bigint
typedef u32 Scalar[UINT233_WORDS];

// n, the order of the generator: 0x01000000000000000000000000000013E974E72F8A6922031D2603CFE0D7
static const Scalar GroupOrder = {
	0x03CFE0D7, 0x22031D26, 0xE72F8A69, 0x0013E974, 0x00000000, 0x00000000, 0x00000000, 0x00000100,
};
static BigIntModulus Order;

static void InitParameters(void)
{
	InitSect233r1Parameters();
	BigIntSetModulus(&Order, GroupOrder, UINT233_WORDS);
}

static void LoadScalar(Scalar out, const ECCPrivateKey src)
{
	UInt233 value;
	LoadUInt233(src, value);
	ReverseWordOrder(value, out, UINT233_WORDS);
}

static void LoadHash(Scalar out, const FinalShaHash hash)
{
	LoadBigEndianNumber(out, UINT233_WORDS, (const u8*)hash, sizeof(FinalShaHash));
}

static void MultiplyPoint(const Scalar scalar, const CurvePoint* point, CurvePoint* result)
{
	UInt233 factor;
	ReverseWordOrder(scalar, factor, UINT233_WORDS);
	MultiplyPointByScalar(factor, point, result, &CurveSect233r1);
}

// out = x mod n
static void GetPointScalar(Scalar out, const CurvePoint* point)
{
	ReverseWordOrder(point->XCoordinate, out, UINT233_WORDS);
	BigIntModReduce(out, out, &Order);
}

static bool IsValidScalar(const Scalar value)
{
	return !BigIntIsZero(value, UINT233_WORDS) && BigIntCompare(value, GroupOrder, UINT233_WORDS) < 0;
}

void ECC_ComputePublicKey(const ECCPrivateKey privateKey, ECCPublicKey* publicKey)
{
	Scalar scalar;
	CurvePoint point;

	InitParameters();
	LoadScalar(scalar, privateKey);
	MultiplyPoint(scalar, &GeneratorSect233r1, &point);
	StoreUInt233Pair((u8*)publicKey, sizeof(ECCPublicKey), &point.XCoordinate);
}

// r = (k * G).x, s = (hash + privateKey * r) / k
bool ECDSA_SignHash(const FinalShaHash hash, const ECCPrivateKey privateKey, const ECCPrivateKey nonce, ECCSignature* signature)
{
	Scalar k;
	Scalar r;
	Scalar s;
	Scalar value;
	CurvePoint point;

	InitParameters();
	LoadScalar(k, nonce);
	MultiplyPoint(k, &GeneratorSect233r1, &point);
	GetPointScalar(r, &point);

	LoadScalar(value, privateKey);
	BigIntModMultiply(s, value, r, &Order);
	LoadHash(value, hash);
	BigIntModAdd(s, s, value, &Order);
	BigIntModInvert(k, k, &Order);
	BigIntModMultiply(s, s, k, &Order);

	StoreBigEndianNumber(signature->R, sizeof(signature->R), r, UINT233_WORDS);
	StoreBigEndianNumber(signature->S, sizeof(signature->S), s, UINT233_WORDS);
	return IsValidScalar(r) && IsValidScalar(s);
}

// valid when (hash / s * G + r / s * publicKey).x = r. Like IOS this does not check that the public key is on the curve
bool ECDSA_VerifyHash(const FinalShaHash hash, const ECCPublicKey* publicKey, const ECCSignature* signature)
{
	Scalar r;
	Scalar s;
	Scalar value;
	CurvePoint point;
	CurvePoint fromHash;
	CurvePoint fromKey;

	LoadBigEndianNumber(r, UINT233_WORDS, signature->R, sizeof(signature->R));
	LoadBigEndianNumber(s, UINT233_WORDS, signature->S, sizeof(signature->S));
	if (!IsValidScalar(r) || !IsValidScalar(s))
		return false;

	InitParameters();
	BigIntModInvert(s, s, &Order);

	LoadHash(value, hash);
	BigIntModMultiply(value, value, s, &Order);
	MultiplyPoint(value, &GeneratorSect233r1, &fromHash);

	BigIntModMultiply(value, r, s, &Order);
	LoadUInt233Pair((const u8*)publicKey, sizeof(ECCPublicKey), &point.XCoordinate);
	MultiplyPoint(value, &point, &fromKey);

	PointAdd(&fromHash, &fromKey, &point, &CurveSect233r1);
	GetPointScalar(value, &point);
	return BigIntCompare(value, r, UINT233_WORDS) == 0;
}
