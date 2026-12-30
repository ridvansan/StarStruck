/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_certificate - checks and creates certificates

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/keyring.h>
#include <ios/processor.h>
#include <string.h>

#include "crypto/iosc_access.h"
#include "crypto/iosc_certificate.h"
#include "crypto/iosc_hash.h"
#include "crypto/iosc_publickey.h"
#include "crypto/seeprom.h"

// where the parts of a certificate are, that depends on the kind of signature and key
typedef struct
{
	const void* Signature;
	KeySubtype SignatureKey;
	const void* SignedData;
	u32 SignedSize;
	KeySubtype KeySubtype;
	const void* Key;
	const void* Exponent;
} CertificateParts;

// what this console is called in its certificates
typedef struct
{
	char Ms[0x40];
	char Ca[0x40];
	char Ng[0x40];
	u32 NgKeyId;
	ECCSignature NgSignature;
} ConsoleNames;

static s32 HashSignedData(const void* data, u32 size, FinalShaHash hash)
{
	IOSCHashContext context = { 0 };
	const s32 ret = GenerateHash(&context, NULL, 0, InitShaState, hash, -1, NULL);
	if (ret != IPC_SUCCESS)
		return ret;

	return GenerateHash(&context, data, size, FinalizeShaState, hash, -1, NULL);
}

// IOS only checks if the caller can read the first 4 bytes. Everything that is used has to be readable here
static s32 ParseCertificate(const Certificate* certificate, CertificateParts* parts)
{
	s32 ret = IOSC_CheckCurrentProcessCanRead(certificate, sizeof(u32));
	if (ret != IPC_SUCCESS)
		return ret;

	switch (certificate->SignatureType)
	{
		case RSA4096_SHA1:
			parts->Signature = certificate->Ca.Signature.Signature;
			parts->SignatureKey = RSA_4096;
			parts->SignedData = certificate->Ca.Signature.Issuer;
			parts->SignedSize = sizeof(CACert) - offsetof(CACert, Signature.Issuer);
			parts->KeySubtype = RSA_2048;
			parts->Key = certificate->Ca.PublicKey.Modulus;
			parts->Exponent = certificate->Ca.PublicKey.Exponent;
			break;
		case RSA2048_SHA1:
			ret = IOSC_CheckCurrentProcessCanRead(certificate, offsetof(SignerCert, PublicKey));
			if (ret != IPC_SUCCESS)
				return ret;

			parts->Signature = certificate->Signer.Signature.Signature;
			parts->SignatureKey = RSA_2048;
			parts->SignedData = certificate->Signer.Signature.Issuer;
			if (certificate->Signer.Header.KeyType == CertificateKeyRSA2048)
			{
				parts->SignedSize = sizeof(SignerCert) - offsetof(SignerCert, Signature.Issuer);
				parts->KeySubtype = RSA_2048;
				parts->Key = certificate->Signer.PublicKey.Modulus;
				parts->Exponent = certificate->Signer.PublicKey.Exponent;
			}
			else if (certificate->Signer.Header.KeyType == CertificateKeyECC)
			{
				parts->SignedSize = sizeof(SignerCertEcc) - offsetof(SignerCertEcc, Signature.Issuer);
				parts->KeySubtype = ECC_233;
				parts->Key = certificate->SignerEcc.PublicKey.Point;
				parts->Exponent = NULL;
			}
			else
				return IOSC_INVALID_FORMAT;
			break;
		case ECDSA_SHA1:
			parts->Signature = certificate->Ecc.Signature.Signature;
			parts->SignatureKey = ECC_233;
			parts->SignedData = certificate->Ecc.Signature.Issuer;
			parts->SignedSize = sizeof(ECCCert) - offsetof(ECCCert, Signature.Issuer);
			parts->KeySubtype = ECC_233;
			parts->Key = certificate->Ecc.PublicKey.Point;
			parts->Exponent = NULL;
			break;
		default:
			return IOSC_INVALID_FORMAT;
	}

	return IOSC_CheckCurrentProcessCanRead(certificate, (u32)parts->SignedData + parts->SignedSize - (u32)certificate);
}

s32 ImportCertificate(const Certificate* certificate, u32 signerHandle, u32 publicKeyHandle)
{
	KeyType keyType = PrivateKey;
	KeySubtype keySubtype = AES_128;
	CertificateParts parts;
	FinalShaHash hash;

	s32 ret = ParseCertificate(certificate, &parts);
	if (ret != IPC_SUCCESS)
		return ret;

	Keyring_GetKeyTypes(signerHandle, &keyType, &keySubtype);
	if (keySubtype != parts.SignatureKey)
		return IOSC_INVALID_OBJTYPE;

	Keyring_GetKeyTypes(publicKeyHandle, &keyType, &keySubtype);
	if (keySubtype != parts.KeySubtype)
		return IOSC_INVALID_OBJTYPE;

	ret = HashSignedData(parts.SignedData, parts.SignedSize, hash);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = VerifyHashSignature(hash, signerHandle, parts.Signature);
	if (ret != IPC_SUCCESS)
		return ret;

	return ImportPublicKey(parts.Key, parts.Exponent, publicKeyHandle);
}

static void GetConsoleNames(ConsoleNames* names)
{
	SEEPROM_GetIdsAndNg(names->Ms, names->Ca, &names->NgKeyId, names->Ng, (u8*)&names->NgSignature);
}

// the names of everything between the root key and the signer. signer is NULL when that is the MS
static s32 WriteIssuer(char issuer[MAX_ISSUER_LENGTH], const ConsoleNames* names, const char* signer)
{
	const int length = signer == NULL ?
	                       snprintf(issuer, MAX_ISSUER_LENGTH, "Root-%s-%s", names->Ca, names->Ms) :
	                       snprintf(issuer, MAX_ISSUER_LENGTH, "Root-%s-%s-%s", names->Ca, names->Ms, signer);

	return length < MAX_ISSUER_LENGTH ? IPC_SUCCESS : IOSC_FAIL_INTERNAL;
}

s32 CreateDeviceCertificate(ECCCert* certificate)
{
	ConsoleNames names;
	ECCPublicKey publicKey;

	s32 ret = GetEccPublicKey(KEYRING_CONST_NG_PRIVATE_KEY, &publicKey);
	if (ret != IPC_SUCCESS)
		return ret;

	GetConsoleNames(&names);
	memset(certificate, 0, sizeof(ECCCert));
	certificate->Signature.Type = ECDSA_SHA1;
	memcpy(certificate->Signature.Signature, &names.NgSignature, sizeof(names.NgSignature));
	ret = WriteIssuer(certificate->Signature.Issuer, &names, NULL);
	if (ret != IPC_SUCCESS)
		return ret;

	certificate->Header.KeyType = CertificateKeyECC;
	strlcpy(certificate->Header.Name, names.Ng, sizeof(certificate->Header.Name));
	certificate->Header.KeyId = names.NgKeyId;
	memcpy(certificate->PublicKey.Point, &publicKey, sizeof(publicKey));
	return IPC_SUCCESS;
}

s32 CreateCertificate(u32 privateKeyHandle, const char* name, ECCCert* certificate)
{
	// what gets signed has to be aligned for the sha engine
	static ECCCert unsignedCertificate ALIGNED(0x40);
	ConsoleNames names;
	ECCPublicKey publicKey;
	ECCSignature signature;
	FinalShaHash hash;

	s32 ret = GetEccPublicKey(privateKeyHandle, &publicKey);
	if (ret != IPC_SUCCESS)
		return ret;

	GetConsoleNames(&names);
	memset(&unsignedCertificate, 0, sizeof(unsignedCertificate));
	unsignedCertificate.Signature.Type = ECDSA_SHA1;
	ret = WriteIssuer(unsignedCertificate.Signature.Issuer, &names, names.Ng);
	if (ret != IPC_SUCCESS)
		return ret;

	unsignedCertificate.Header.KeyType = CertificateKeyECC;
	strlcpy(unsignedCertificate.Header.Name, name, sizeof(unsignedCertificate.Header.Name));
	memcpy(unsignedCertificate.PublicKey.Point, &publicKey, sizeof(publicKey));

	ret = HashSignedData(unsignedCertificate.Signature.Issuer,
	                     sizeof(ECCCert) - offsetof(ECCCert, Signature.Issuer), hash);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = SignHash(hash, KEYRING_CONST_NG_PRIVATE_KEY, &signature);
	if (ret != IPC_SUCCESS)
		return ret;

	*certificate = unsignedCertificate;
	memcpy(certificate->Signature.Signature, &signature, sizeof(signature));
	return IPC_SUCCESS;
}
