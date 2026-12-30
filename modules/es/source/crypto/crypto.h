/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - signatures, keys and the crypto commands

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/aes.h>
#include <ios/certificate.h>
#include <ios/keyring.h>
#include <ios/sha.h>

#include "es_types.h"

// for a key that is not wanted
#define NO_KEY ((u32) - 1)

typedef enum
{
	TmdContainer = 0,
	TicketContainer = 1,
	DeviceCertificateContainer = 2,
} ContainerType;

// the aes engine invalidates whole cache lines, so a single block needs one of its own
typedef union
{
	AESBlock Block;
	u8 CacheLine[0x20];
} __attribute__((aligned(0x20))) EngineBlock;

s32 CreateKey(KeyType type, KeySubtype subtype, u32* handle);
void DeleteKey(u32* handle);

s32 HashData(const void* data, u32 size, FinalShaHash hash);

// Checks the signature of a tmd, a ticket or the certificate of a console and the certificates up to the root key.
// When updateStore is set these certificates are kept in the certificate store.
// The key of a console certificate is imported into deviceHandle, that can be NO_KEY
s32 VerifyContainer(ContainerType type, const void* container, u32 size, const void* certificates,
                    u32 certificatesSize, bool updateStore, u32 deviceHandle);
// the same, with the certificates of the certificate store
s32 VerifyContainerWithStore(ContainerType type, const void* container, u32 size, bool updateStore);

// Decrypts the title key of a ticket into a new key object
s32 ImportTitleKey(const Ticketv0* ticket, u32 handle);

// ioctlv 0x2C and 0x2D
s32 EncryptWithKey(u32 userId, u32 keyHandle, void* iv, const void* input, u32 size, void* output);
s32 DecryptWithKey(u32 userId, u32 keyHandle, void* iv, const void* input, u32 size, void* output);

// ioctlv 0x30: signs with a new key, that comes with a certificate from the console for the active title
s32 SignData(const void* data, u32 size, void* signature, ECCCert* certificate);
// ioctlv 0x31: checks such a signature, from any console
s32 VerifySignedData(const void* data, u32 size, const void* signature, const void* certificates, u32 certificatesSize);

// ioctlv 0x45
s32 HasKoreanKey(void);
