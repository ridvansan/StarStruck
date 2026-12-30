/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_test - the syscalls of iosc for certificates, signatures and keys

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <string.h>

#include "crypto/iosc.h"
#include "crypto/iosc_prng.h"
#include "crypto/mock_console.h"
#include "iosc_vectors.h"
#include "runtime/mock_kernel.h"
#include "runtime/software_engines.h"
#include "runtime/test.h"
#include "scheduler/threads.h"

#define DELETED_KEY 31

// A syscall runs on a copy of the stack of the thread, that is written back when it is done.
// So everything that iosc writes to can not be on the stack in here
static Certificate Buffer ALIGNED(0x40);
static ECCCert OutputCertificate ALIGNED(0x40);
static ECCSignature OutputSignature;
static u32 OutputValue;
static u32 RootHandle, CaHandle, CpHandle, MsHandle, NgHandle, TitleHandle;

static u32 CreateKey(KeyType type, KeySubtype subtype)
{
	CHECK_EQUAL(IOSC_CreateObject(&OutputValue, type, subtype), IPC_SUCCESS);
	return OutputValue;
}

static s32 ImportCertificateFrom(const u8* certificate, u32 size, u32 signerHandle, u32 publicKeyHandle)
{
	memset(&Buffer, 0xEE, sizeof(Buffer));
	memcpy(&Buffer, certificate, size);
	return IOSC_ImportCertificate(&Buffer, signerHandle, publicKeyHandle);
}

static void TestEngines(void)
{
	// FIPS 197 and "abc" of FIPS 180
	const FinalShaHash expectedHash = { 0xA9993E36, 0x4706816A, 0xBA3E2571, 0x7850C26C, 0x9CD0D89D };
	const u8 expected[] = { 0x69, 0xC4, 0xE0, 0xD8, 0x6A, 0x7B, 0x04, 0x30,
		                    0xD8, 0xCD, 0xB7, 0x80, 0x70, 0xB4, 0xC5, 0x5A };
	AESBlock key, data, iv = { 0 }, output;
	ShaContext context;
	FinalShaHash hash;

	for (u32 index = 0; index < sizeof(AESBlock); index++)
	{
		key[index] = (u8)index;
		data[index] = (u8)(index * 0x11);
	}
	SoftwareAesEncrypt(key, iv, data, sizeof(data), output);
	CHECK_BYTES(output, expected, sizeof(expected));
	memset(iv, 0, sizeof(iv));
	SoftwareAesDecrypt(key, iv, output, sizeof(output), output);
	CHECK_BYTES(output, data, sizeof(data));

	SoftwareSha1(&context, InitShaState, NULL, 0, hash);
	SoftwareSha1(&context, FinalizeShaState, "abc", 3, hash);
	CHECK_BYTES(hash, expectedHash, sizeof(hash));
}

static void TestRandomNumbers(void)
{
	static u8 output[128];
	u32 offset = 0;

	for (u32 index = 0; index < ARRAY_LENGTH(RandomSizes); index++)
	{
		memset(output, 0xEE, sizeof(output));
		CHECK_EQUAL(GenerateRandomBytes(output, RandomSizes[index]), IPC_SUCCESS);
		CHECK_BYTES(output, RandomBytes + offset, RandomSizes[index]);
		CHECK_EQUAL(output[RandomSizes[index]], 0xEE);
		offset += RandomSizes[index];
	}

	MockCheckResources();
}

// the numbers go on, so this has to run after the tests with vectors
static void TestGenerateRandom(void)
{
	static u8 random[2][20];
	memset(random, 0, sizeof(random));
	CHECK_EQUAL(IOSC_GenerateRandom(random[0], sizeof(random[0]) - 1), IPC_SUCCESS);
	CHECK_EQUAL(random[0][sizeof(random[0]) - 1], 0);
	CHECK_EQUAL(IOSC_GenerateRandom(random[1], sizeof(random[1])), IPC_SUCCESS);
	CHECK(memcmp(random[0], random[1], sizeof(random[0]) - 1) != 0);
	MockSetProtectedMemory(NULL, 0, &random[1][19], 1);
	memset(random, 0, sizeof(random));
	CHECK_EQUAL(IOSC_GenerateRandom(random[1], sizeof(random[1])), IPC_EINVAL);
	CHECK_BYTES(random[1], random[0], sizeof(random[1]));
	MockSetProtectedMemory(NULL, 0, NULL, 0);

	MockCheckResources();
}

static void CheckExport(KeySubtype subtype, u32 size, bool hasExponent)
{
	static u8 key[0x200], exported[0x200 + 1];
	static u32 exponent;
	const u32 expectedExponent = 0x00010001;
	const u32 handle = CreateKey(PublicKey, subtype);

	for (u32 index = 0; index < size; index++) key[index] = (u8)(index * 7 + index / 0x100 + 1);
	exponent = expectedExponent;
	CHECK_EQUAL(IOSC_ImportPublicKey(key, &exponent, handle), IPC_SUCCESS);

	memset(exported, 0xEE, sizeof(exported));
	exponent = 0xEEEEEEEE;
	CHECK_EQUAL(IOSC_ExportPublicKey(exported, &exponent, handle), IPC_SUCCESS);
	CHECK_BYTES(exported, key, size);
	CHECK_EQUAL(exported[size], 0xEE);
	CHECK_EQUAL(exponent, hasExponent ? expectedExponent : 0xEEEEEEEE);

	memset(exported, 0xEE, sizeof(exported));
	CHECK_EQUAL(IOSC_ExportPublicKey(exported, NULL, handle), IPC_SUCCESS);
	CHECK_BYTES(exported, key, size);

	MockSetProtectedMemory(NULL, 0, &exported[size - 1], 1);
	CHECK_EQUAL(IOSC_ExportPublicKey(exported, &exponent, handle), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, &exponent, sizeof(exponent));
	CHECK_EQUAL(IOSC_ExportPublicKey(exported, &exponent, handle), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, NULL, 0);

	MockSetProcess(DIId);
	CHECK_EQUAL(IOSC_ExportPublicKey(exported, &exponent, handle), IOSC_EACCES);
	MockSetProcess(ESId);
	CHECK_EQUAL(IOSC_DeleteObject(handle), IPC_SUCCESS);
}

static void TestExportPublicKey(void)
{
	static u8 output[0x200];
	const KeyType types[] = { PrivateKey, PublicAndPrivateKey };

	CheckExport(ECC_233, sizeof(ECCPublicKey), false);
	CheckExport(RSA_2048, 0x100, true);
	CheckExport(RSA_4096, 0x200, true);

	// nothing private comes out
	memset(output, 0xEE, sizeof(output));
	for (u32 index = 0; index < ARRAY_LENGTH(types); index++)
	{
		const u32 handle = CreateKey(types[index], ECC_233);
		CHECK_EQUAL(IOSC_GenerateKey(handle), IPC_SUCCESS);
		CHECK_EQUAL(IOSC_ExportPublicKey(output, NULL, handle), IOSC_INVALID_OBJTYPE);
		CHECK_EQUAL(IOSC_DeleteObject(handle), IPC_SUCCESS);
	}
	CHECK_EQUAL(IOSC_ExportPublicKey(output, NULL, KEYRING_CONST_NG_PRIVATE_KEY), IOSC_EACCES);
	CHECK_EQUAL(IOSC_ExportPublicKey(output, NULL, RSA4096_ROOTKEY), IOSC_EACCES);
	CHECK_EQUAL(IOSC_ExportPublicKey(output, NULL, DELETED_KEY), IOSC_EACCES);
	for (u32 index = 0; index < sizeof(output); index++) CHECK_EQUAL(output[index], 0xEE);

	MockCheckResources();
}

static void TestDiscHashes(void)
{
	static u8 data[DISC_CLUSTER_DATA_SIZE] ALIGNED(0x20);
	static DiscClusterHashes hashes ALIGNED(0x20);
	static FinalShaHash h3;
	const IoctlvMessageData* request = MockGetDiscRequest();

	CHECK_EQUAL(IOSC_CheckDiHashes(data, &hashes, 3, 5, h3), IOSC_EACCES);
	MockSetProcess(DIId);
	CHECK_EQUAL(IOSC_CheckDiHashes(data + 1, &hashes, 3, 5, h3), IOSC_INVALID_ALIGN);
	CHECK_EQUAL(IOSC_CheckDiHashes(data, (const DiscClusterHashes*)((u32)&hashes + 0x10), 3, 5, h3), IOSC_INVALID_ALIGN);
	MockSetProtectedMemory(NULL, 0, &data[sizeof(data) - 1], 1);
	CHECK_EQUAL(IOSC_CheckDiHashes(data, &hashes, 3, 5, h3), IPC_EINVAL);
	MockSetProtectedMemory((const u8*)(&hashes + 1) - 1, 1, NULL, 0);
	CHECK_EQUAL(IOSC_CheckDiHashes(data, &hashes, 3, 5, h3), IPC_EINVAL);
	MockSetProtectedMemory(&h3[4], sizeof(u32), NULL, 0);
	CHECK_EQUAL(IOSC_CheckDiHashes(data, &hashes, 3, 5, h3), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, NULL, 0);
	CHECK_EQUAL(IOSC_CheckDiHashes(data, &hashes, 8, 5, h3), IOSC_EINVAL);
	CHECK(request[0].Data == NULL);

	CHECK_EQUAL(IOSC_CheckDiHashes(data, &hashes, 3, 5, h3), IPC_SUCCESS);
	CHECK(request[0].Data == data && request[1].Data == &hashes && request[4].Data == h3);
	CHECK_EQUAL(*(const u32*)request[2].Data, 3 * 20);
	CHECK_EQUAL(*(const u32*)request[3].Data, 5 * 20);

	MockSetBrokenEngines(true);
	CHECK_EQUAL(IOSC_CheckDiHashes(data, &hashes, 3, 5, h3), IPC_EACCES);
	MockSetBrokenEngines(false);
	MockSetProcess(ESId);
	MockCheckResources();
}

static void CheckGeneratedKey(KeyType type, KeySubtype subtype, const u8* expected, u32 size)
{
	u8 key[sizeof(ECCPublicAndPrivateKey)];
	const u32 handle = CreateKey(type, subtype);

	CHECK_EQUAL(IOSC_GenerateKey(handle), IPC_SUCCESS);
	CHECK_EQUAL(Keyring_GetKey(handle, key, size), IPC_SUCCESS);
	CHECK_BYTES(key, expected, size);
	CHECK_EQUAL(KeyringMetadata[handle].Zeroes, 2);
	CHECK_EQUAL(IOSC_DeleteObject(handle), IPC_SUCCESS);
}

static void TestGenerateKey(void)
{
	CheckGeneratedKey(PrivateKey, AES_128, GeneratedAesKey, sizeof(GeneratedAesKey));
	CheckGeneratedKey(PrivateKey, HMAC, GeneratedHmacKey, sizeof(GeneratedHmacKey));
	CheckGeneratedKey(PrivateKey, ECC_233, GeneratedEccPrivateKey, sizeof(GeneratedEccPrivateKey));
	CheckGeneratedKey(PublicAndPrivateKey, ECC_233, GeneratedEccKeyPair, sizeof(GeneratedEccKeyPair));

	const u32 publicKey = CreateKey(PublicKey, ECC_233);
	CHECK_EQUAL(IOSC_GenerateKey(publicKey), IOSC_INVALID_OBJTYPE);
	CHECK_EQUAL(IOSC_DeleteObject(publicKey), IPC_SUCCESS);
	CHECK_EQUAL(IOSC_GenerateKey(KEYRING_CONST_NG_PRIVATE_KEY), IOSC_EACCES);
	CHECK_EQUAL(IOSC_GenerateKey(RSA4096_ROOTKEY), IOSC_EACCES);
	CHECK_EQUAL(IOSC_GenerateKey(DELETED_KEY), IOSC_EACCES);

	MockCheckResources();
}

static void TestSignatures(void)
{
	static FinalShaHash hash;
	memcpy(hash, SignedHash, sizeof(hash));

	// the key the numbers in the vectors are for
	TitleHandle = CreateKey(PublicAndPrivateKey, ECC_233);
	CHECK_EQUAL(Keyring_SetKey(TitleHandle, GeneratedEccKeyPair, sizeof(GeneratedEccKeyPair)), IPC_SUCCESS);

	CHECK_EQUAL(IOSC_GeneratePublicKeySign(hash, sizeof(hash), TitleHandle, &OutputSignature), IPC_SUCCESS);
	CHECK_BYTES(&OutputSignature, HashSignature, sizeof(HashSignature));
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(hash, sizeof(hash), TitleHandle, &OutputSignature), IPC_SUCCESS);
	hash[4] ^= 1;
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(hash, sizeof(hash), TitleHandle, &OutputSignature), IOSC_FAIL_CHECKVALUE);
	hash[4] ^= 1;

	CHECK_EQUAL(IOSC_VerifyPublicKeySign(hash, sizeof(hash) + 1, TitleHandle, &OutputSignature), IOSC_INVALID_SIZE);
	CHECK_EQUAL(IOSC_GeneratePublicKeySign(hash, 0, TitleHandle, &OutputSignature), IOSC_INVALID_SIZE);
	// only possible with the right kind of key
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(hash, sizeof(hash), KEYRING_CONST_NG_PRIVATE_KEY, &OutputSignature),
	            IOSC_INVALID_OBJTYPE);
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(hash, sizeof(hash), KEYRING_CONST_OTP_COMMON_KEY, &OutputSignature), IOSC_EINVAL);
	CHECK_EQUAL(IOSC_GeneratePublicKeySign(hash, sizeof(hash), KEYRING_CONST_OTP_COMMON_KEY, &OutputSignature),
	            IOSC_INVALID_OBJTYPE);
	CHECK_EQUAL(IOSC_GeneratePublicKeySign(hash, sizeof(hash), RSA4096_ROOTKEY, &OutputSignature), IOSC_INVALID_OBJTYPE);

	// memory the caller has no access to
	MockSetProtectedMemory((u8*)hash + sizeof(hash) - 1, 1, NULL, 0);
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(hash, sizeof(hash), TitleHandle, &OutputSignature), IPC_EINVAL);
	CHECK_EQUAL(IOSC_GeneratePublicKeySign(hash, sizeof(hash), TitleHandle, &OutputSignature), IPC_EINVAL);
	MockSetProtectedMemory(&OutputSignature.S[sizeof(OutputSignature.S) - 1], 1, NULL, 0);
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(hash, sizeof(hash), TitleHandle, &OutputSignature), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, &OutputSignature, sizeof(OutputSignature));
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(hash, sizeof(hash), TitleHandle, &OutputSignature), IPC_SUCCESS);
	CHECK_EQUAL(IOSC_GeneratePublicKeySign(hash, sizeof(hash), TitleHandle, &OutputSignature), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, NULL, 0);
	CHECK_BYTES(&OutputSignature, HashSignature, sizeof(HashSignature));

	// the root key does not have to be in the keyring
	memset(&Buffer, 0, sizeof(Buffer));
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(hash, sizeof(hash), RSA4096_ROOTKEY, &Buffer), IOSC_FAIL_CHECKVALUE);
}

static void TestCreateCertificates(void)
{
	static char name[0x40] = "AP0001000157494E44";

	memset(&OutputCertificate, 0xEE, sizeof(OutputCertificate));
	CHECK_EQUAL(IOSC_GenerateCertificate(TitleHandle, name, &OutputCertificate), IPC_SUCCESS);
	CHECK_BYTES(&OutputCertificate, ApCertificate, sizeof(ApCertificate));

	memset(&OutputCertificate, 0xEE, sizeof(OutputCertificate));
	CHECK_EQUAL(IOSC_GetDeviceCertificate(&OutputCertificate), IPC_SUCCESS);
	CHECK_BYTES(&OutputCertificate, NgCertificate, sizeof(NgCertificate));

	CHECK_EQUAL(IOSC_GenerateCertificate(KEYRING_CONST_OTP_COMMON_KEY, name, &OutputCertificate), IOSC_INVALID_OBJTYPE);
	MockSetProtectedMemory(NULL, 0, (u8*)&OutputCertificate + sizeof(OutputCertificate) - 1, 1);
	CHECK_EQUAL(IOSC_GetDeviceCertificate(&OutputCertificate), IPC_EINVAL);
	CHECK_EQUAL(IOSC_GenerateCertificate(TitleHandle, name, &OutputCertificate), IPC_EINVAL);
	MockSetProtectedMemory(name + sizeof(name) - 1, 1, NULL, 0);
	CHECK_EQUAL(IOSC_GenerateCertificate(TitleHandle, name, &OutputCertificate), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, NULL, 0);
	CHECK_BYTES(&OutputCertificate, NgCertificate, sizeof(NgCertificate));
}

// root -> CA -> CP and MS -> NG -> AP
static void TestCertificateChain(void)
{
	static u8 exponent[] = { 0x00, 0x01, 0x00, 0x01 };
	u8 key[0x100];

	RootHandle = CreateKey(PublicKey, RSA_4096);
	CaHandle = CreateKey(PublicKey, RSA_2048);
	CpHandle = CreateKey(PublicKey, RSA_2048);
	MsHandle = CreateKey(PublicKey, ECC_233);
	NgHandle = CreateKey(PublicKey, ECC_233);
	const u32 apHandle = CreateKey(PublicKey, ECC_233);

	CHECK_EQUAL(IOSC_ImportPublicKey(RootModulus, exponent, RootHandle), IPC_SUCCESS);
	CHECK_EQUAL(ImportCertificateFrom(CaCertificate, sizeof(CaCertificate), RootHandle, CaHandle), IPC_SUCCESS);
	CHECK_EQUAL(ImportCertificateFrom(CpCertificate, sizeof(CpCertificate), CaHandle, CpHandle), IPC_SUCCESS);
	CHECK_EQUAL(ImportCertificateFrom(MsCertificate, sizeof(MsCertificate), CaHandle, MsHandle), IPC_SUCCESS);
	CHECK_EQUAL(ImportCertificateFrom(NgCertificate, sizeof(NgCertificate), MsHandle, NgHandle), IPC_SUCCESS);
	CHECK_EQUAL(ImportCertificateFrom(ApCertificate, sizeof(ApCertificate), NgHandle, apHandle), IPC_SUCCESS);

	CHECK_EQUAL(Keyring_GetKey(CpHandle, key, sizeof(CpModulus)), IPC_SUCCESS);
	CHECK_BYTES(key, CpModulus, sizeof(CpModulus));
	CHECK_BYTES(&KeyringMetadata[CpHandle].Metadata, exponent, sizeof(exponent));
	CHECK_EQUAL(Keyring_GetKey(apHandle, key, sizeof(ECCPublicKey)), IPC_SUCCESS);
	CHECK_BYTES(key, GeneratedEccKeyPair + sizeof(ECCPrivateKey), sizeof(ECCPublicKey));

	// signed by the title, checked with the certificate that says it is the title
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(SignedHash, sizeof(SignedHash), apHandle, HashSignature), IPC_SUCCESS);
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(SignedHash, sizeof(SignedHash), NgHandle, HashSignature), IOSC_FAIL_CHECKVALUE);
	CHECK_EQUAL(IOSC_DeleteObject(apHandle), IPC_SUCCESS);
}

// a bad certificate leaves the key it was for alone
static void CheckBadCertificate(const u8* certificate, u32 size, u32 offset, u32 signerHandle, u32 publicKeyHandle, s32 expected)
{
	static u8 changed[sizeof(Certificate)];
	static u8 before[0x100], after[0x100];
	u32 keySize = 0;

	memcpy(changed, certificate, size);
	changed[offset] ^= 1;
	CHECK_EQUAL(Keyring_FindKeySize(&keySize, publicKeyHandle), IPC_SUCCESS);
	CHECK_EQUAL(Keyring_GetKey(publicKeyHandle, before, keySize), IPC_SUCCESS);
	CHECK_EQUAL(ImportCertificateFrom(changed, size, signerHandle, publicKeyHandle), expected);
	CHECK_EQUAL(Keyring_GetKey(publicKeyHandle, after, keySize), IPC_SUCCESS);
	CHECK_BYTES(after, before, keySize);
}

static void TestBadCertificates(void)
{
	// the signature, the first and the last byte that are signed
	CheckBadCertificate(CaCertificate, sizeof(CaCertificate), 0x100, RootHandle, CaHandle, IOSC_FAIL_CHECKVALUE);
	CheckBadCertificate(CaCertificate, sizeof(CaCertificate), 0x240, RootHandle, CaHandle, IOSC_FAIL_CHECKVALUE);
	CheckBadCertificate(CaCertificate, sizeof(CaCertificate), 0x3FF, RootHandle, CaHandle, IOSC_FAIL_CHECKVALUE);
	CheckBadCertificate(CpCertificate, sizeof(CpCertificate), 0x140, CaHandle, CpHandle, IOSC_FAIL_CHECKVALUE);
	CheckBadCertificate(CpCertificate, sizeof(CpCertificate), 0x2FF, CaHandle, CpHandle, IOSC_FAIL_CHECKVALUE);
	CheckBadCertificate(MsCertificate, sizeof(MsCertificate), 0x23F, CaHandle, MsHandle, IOSC_FAIL_CHECKVALUE);
	CheckBadCertificate(NgCertificate, sizeof(NgCertificate), 0x3F, MsHandle, NgHandle, IOSC_FAIL_CHECKVALUE);
	CheckBadCertificate(NgCertificate, sizeof(NgCertificate), 0x80, MsHandle, NgHandle, IOSC_FAIL_CHECKVALUE);
	CheckBadCertificate(NgCertificate, sizeof(NgCertificate), 0x17F, MsHandle, NgHandle, IOSC_FAIL_CHECKVALUE);
	// an unknown kind of signature and key
	CheckBadCertificate(CaCertificate, sizeof(CaCertificate), 0, RootHandle, CaHandle, IOSC_INVALID_FORMAT);
	CheckBadCertificate(CpCertificate, sizeof(CpCertificate), 0x180, CaHandle, CpHandle, IOSC_INVALID_FORMAT);

	// the wrong signer: another key, a key of another kind, the real root key
	CHECK_EQUAL(ImportCertificateFrom(CpCertificate, sizeof(CpCertificate), CpHandle, CaHandle), IOSC_FAIL_CHECKVALUE);
	CHECK_EQUAL(ImportCertificateFrom(CpCertificate, sizeof(CpCertificate), RootHandle, CpHandle), IOSC_INVALID_OBJTYPE);
	CHECK_EQUAL(ImportCertificateFrom(NgCertificate, sizeof(NgCertificate), CaHandle, NgHandle), IOSC_INVALID_OBJTYPE);
	CHECK_EQUAL(ImportCertificateFrom(CaCertificate, sizeof(CaCertificate), RSA4096_ROOTKEY, CaHandle), IOSC_FAIL_CHECKVALUE);
	// the key does not fit
	CHECK_EQUAL(ImportCertificateFrom(CpCertificate, sizeof(CpCertificate), CaHandle, MsHandle), IOSC_INVALID_OBJTYPE);
	CHECK_EQUAL(ImportCertificateFrom(MsCertificate, sizeof(MsCertificate), CaHandle, CpHandle), IOSC_INVALID_OBJTYPE);

	// every kind of certificate has to be readable up to the last byte, and not further than that
	const struct
	{
		const u8* Certificate;
		u32 Size;
		u32 SignerHandle;
		u32 KeyHandle;
	} certificates[] = { { CaCertificate, sizeof(CaCertificate), RootHandle, CaHandle },
		                 { CpCertificate, sizeof(CpCertificate), CaHandle, CpHandle },
		                 { MsCertificate, sizeof(MsCertificate), CaHandle, MsHandle },
		                 { NgCertificate, sizeof(NgCertificate), MsHandle, NgHandle } };
	for (u32 index = 0; index < ARRAY_LENGTH(certificates); index++)
	{
		const u8* certificate = certificates[index].Certificate;
		const u32 size = certificates[index].Size;
		MockSetProtectedMemory((u8*)&Buffer + size, sizeof(Buffer) - size, &Buffer, sizeof(Buffer));
		CHECK_EQUAL(ImportCertificateFrom(certificate, size, certificates[index].SignerHandle,
		                                  certificates[index].KeyHandle),
		            IPC_SUCCESS);
		MockSetProtectedMemory((u8*)&Buffer + size - 1, 1, NULL, 0);
		CHECK_EQUAL(ImportCertificateFrom(certificate, size, certificates[index].SignerHandle,
		                                  certificates[index].KeyHandle),
		            IPC_EINVAL);
	}
	MockSetProtectedMemory(&Buffer, sizeof(u32), NULL, 0);
	CHECK_EQUAL(ImportCertificateFrom(NgCertificate, sizeof(NgCertificate), MsHandle, NgHandle), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, NULL, 0);

	MockSetBrokenEngines(true);
	CHECK(ImportCertificateFrom(NgCertificate, sizeof(NgCertificate), MsHandle, NgHandle) != IPC_SUCCESS);
	CHECK(IOSC_GenerateKey(TitleHandle) != IPC_SUCCESS);
	CHECK(IOSC_GeneratePublicKeySign(SignedHash, sizeof(SignedHash), TitleHandle, &OutputSignature) != IPC_SUCCESS);
	MockSetBrokenEngines(false);
}

static void TestOwnership(void)
{
	const u32 es = 1 << ESId, di = 1 << DIId, net = 1 << NetId;

	CHECK_EQUAL(IOSC_GetOwnership(NgHandle, &OutputValue), IPC_SUCCESS);
	CHECK_EQUAL(OutputValue, es);

	// somebody else can not use or take the key
	MockSetProcess(DIId);
	CHECK_EQUAL(IOSC_GetOwnership(NgHandle, &OutputValue), IOSC_EACCES);
	CHECK_EQUAL(IOSC_SetOwnership(NgHandle, di), IOSC_EACCES);
	CHECK_EQUAL(IOSC_GenerateKey(TitleHandle), IOSC_EACCES);
	CHECK_EQUAL(IOSC_GeneratePublicKeySign(SignedHash, sizeof(SignedHash), TitleHandle, &OutputSignature), IOSC_EACCES);
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(SignedHash, sizeof(SignedHash), NgHandle, HashSignature), IOSC_EACCES);
	CHECK_EQUAL(ImportCertificateFrom(NgCertificate, sizeof(NgCertificate), MsHandle, NgHandle), IOSC_EACCES);
	// a certificate can only be imported by the owner of both keys
	const u32 diHandle = CreateKey(PublicKey, ECC_233);
	CHECK_EQUAL(ImportCertificateFrom(NgCertificate, sizeof(NgCertificate), MsHandle, diHandle), IOSC_EACCES);
	MockSetProcess(ESId);
	CHECK_EQUAL(ImportCertificateFrom(NgCertificate, sizeof(NgCertificate), MsHandle, diHandle), IOSC_EACCES);
	MockSetProcess(DIId);
	CHECK_EQUAL(IOSC_DeleteObject(diHandle), IPC_SUCCESS);
	MockSetProcess(ESId);

	// the kernel and FS are left out, the caller stays an owner
	CHECK_EQUAL(IOSC_SetOwnership(NgHandle, di | net | 1 << KernelId | 1 << FSId), IPC_SUCCESS);
	CHECK_EQUAL(IOSC_GetOwnership(NgHandle, &OutputValue), IPC_SUCCESS);
	CHECK_EQUAL(OutputValue, es | di | net);
	MockSetProcess(DIId);
	CHECK_EQUAL(IOSC_VerifyPublicKeySign(SignedHash, sizeof(SignedHash), NgHandle, HashSignature), IOSC_FAIL_CHECKVALUE);
	// a key with more owners can not be changed, not even by the first one
	CHECK_EQUAL(IOSC_SetOwnership(NgHandle, di), IOSC_EACCES);
	MockSetProcess(ESId);
	CHECK_EQUAL(IOSC_SetOwnership(NgHandle, es), IOSC_EACCES);

	CHECK_EQUAL(IOSC_SetOwnership(RSA4096_ROOTKEY, es), IOSC_EINVAL);
	CHECK_EQUAL(IOSC_GetOwnership(RSA4096_ROOTKEY, &OutputValue), IOSC_EINVAL);
	CHECK_EQUAL(IOSC_SetOwnership(DELETED_KEY, es), IOSC_EINVAL);
	CHECK_EQUAL(IOSC_GetOwnership(DELETED_KEY, &OutputValue), IOSC_EACCES);
	MockSetProtectedMemory(NULL, 0, &OutputValue, sizeof(OutputValue));
	CHECK_EQUAL(IOSC_GetOwnership(NgHandle, &OutputValue), IPC_EINVAL);
	MockSetProtectedMemory(NULL, 0, NULL, 0);
}

int main(void)
{
	const MockConsole console = {
		.NgPrivateKey = NgPrivateKey,
		.RngSeed = RngSeed,
		.BootCount = BootCount,
		.MsName = "MS00000002",
		.CaName = "CA00000001",
		.NgName = "NG12ab34cd",
		.NgKeyId = 0x6AAB8C59,
		.NgSignature = NgCertificate + sizeof(u32),
	};

	MockStart(&console);
	MockSetProcess(ESId);

	TestEngines();
	TestRandomNumbers();
	TestGenerateKey();
	TestSignatures();
	TestCreateCertificates();
	TestCertificateChain();
	TestBadCertificates();
	TestOwnership();

	const u32 handles[] = { RootHandle, CaHandle, CpHandle, MsHandle, NgHandle, TitleHandle };
	for (u32 index = 0; index < ARRAY_LENGTH(handles); index++)
		CHECK_EQUAL(IOSC_DeleteObject(handles[index]), IPC_SUCCESS);
	MockCheckResources();

	TestGenerateRandom();
	TestExportPublicKey();
	TestDiscHashes();

	const u32 stackUse = MockGetIoscStackUse();
	CHECK(stackUse < IOSC_STACK_SIZE * 7 / 8);
	TestPrint("iosc: %d of %d bytes of the iosc stack used\n", stackUse, IOSC_STACK_SIZE);
	return TestFinish("iosc");
}
