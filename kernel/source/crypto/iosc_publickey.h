/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_publickey - keys and signatures of the keyring

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/sha.h>

#include "crypto/iosc_ecdh.h"

// These work on keys of the keyring and do not check who owns them, that is up to the syscalls in iosc.c

s32 ImportPublicKey(const void* keyData, const void* metadata, u32 keyHandle);
// the opposite of an import. The exponent is only there for an RSA key, and can be NULL
s32 ExportPublicKey(void* keyData, void* exponent, u32 keyHandle);
// fills a private key with random numbers, together with its public key if the keyring entry has both
s32 GeneratePrivateKey(u32 keyHandle);
// the ECC public key of any key: a private key gets it calculated
s32 GetEccPublicKey(u32 keyHandle, ECCPublicKey* publicKey);

// signs with an ECC private key
s32 SignHash(const FinalShaHash hash, u32 privateKeyHandle, ECCSignature* signature);
// IOSC_FAIL_CHECKVALUE when the signature is wrong. The size of the signature is the one of Keyring_GetSignatureSize
s32 VerifyHashSignature(const FinalShaHash hash, u32 publicKeyHandle, const void* signature);
