/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_ecdsa - elliptic curve signatures on sect233r1

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/sha.h>

#include "crypto/iosc_ecdh.h"

// the public key that belongs to a private key (masked to 233 bits)
void ECC_ComputePublicKey(const ECCPrivateKey privateKey, ECCPublicKey* publicKey);

// nonce has to be random and may never be used for 2 signatures, that would give the private key away.
// Returns false when the nonce can not be used (r or s is 0), which does not happen for random numbers
bool ECDSA_SignHash(const FinalShaHash hash, const ECCPrivateKey privateKey, const ECCPrivateKey nonce,
                    ECCSignature* signature);
bool ECDSA_VerifyHash(const FinalShaHash hash, const ECCPublicKey* publicKey, const ECCSignature* signature);
