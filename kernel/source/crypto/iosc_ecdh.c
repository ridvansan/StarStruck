/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_ecdh - iosc's eliptic curve Diffie-Hellman implementation

	Copyright (C) 2021	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/iosc.h>
#include <ios/sha.h>
#include <string.h>

#include "crypto/iosc_ecdh.h"
#include "crypto/iosc_hash.h"
#include "crypto/iosc_sect233r1.h"
#include "crypto/ellipticCurve/curvePoint.h"
#include "crypto/ellipticCurve/uint233.h"

// the x coordinate that is hashed.
// aligned for sha engine
static u8 PointStorage[SHA_BLOCK_SIZE] ALIGNED(SHA_BLOCK_SIZE) = { 0 };

static void HashEccSharedPoint(const UInt233 x, void* digestOut)
{
	FinalShaHash hashOutput;
	IOSCHashContext context;

	StoreUInt233(PointStorage, x);
	GenerateHash(&context, NULL, 0, InitShaState, hashOutput, -1, NULL);
	GenerateHash(&context, PointStorage, UINT233_NUM_BYTES, FinalizeShaState, hashOutput, -1, NULL);
	memcpy(digestOut, hashOutput, sizeof(FinalShaHash));
}

// out = the first outSize bytes of SHA-1(x of privateKey * publicKey), outSize has to be below 0x1f. Returns true when it is not and
// nothing is written. The private key is 30 bytes (masked to 233 bits), the public key is x || y (60 bytes) and is not validated at all
bool ECDH_ComputeSharedSecretHash(const ECCPrivateKey privateKey, const ECCPublicKey* publicKey, u8* out, u32 outSize)
{
	UInt233 digest;
	CurvePoint point;
	UInt233 sharedX;
	UInt233 scalar;

	if (outSize >= sizeof(ECCPrivateKey) + 1)
		return true;

	InitSect233r1Parameters();
	LoadUInt233(privateKey, scalar);
	LoadUInt233Pair((const u8*)publicKey, sizeof(ECCPublicKey), (UInt233*)&point);
	MultiplyPointByScalarX(&GeneratorSect233r1, &CurveSect233r1, &point, scalar, sharedX);
	HashEccSharedPoint(sharedX, digest);
	memcpy(out, digest, outSize);

	return false;
}
