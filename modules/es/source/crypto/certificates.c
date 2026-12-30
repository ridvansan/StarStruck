/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - finding and storing certificates

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <string.h>

#include "crypto/certificates.h"
#include "filesystem/fs.h"
#include "memory.h"

#define CERTIFICATE_STORE "/sys/cert.sys"

static s32 ParseCertificate(const Certificate* certificate, u32 availableSize, CertificateInfo* info)
{
	const CertificateHeader* header;

	info->Certificate = certificate;
	if (availableSize < sizeof(ECCCert))
		return ES_UNKNOWN_ISSUER;

	switch (certificate->SignatureType)
	{
		case RSA4096_SHA1:
			info->Size = sizeof(CACert);
			info->Issuer = certificate->Ca.Signature.Issuer;
			header = &certificate->Ca.Header;
			break;
		case RSA2048_SHA1:
			if (availableSize < sizeof(SignerCertEcc))
				return ES_UNKNOWN_ISSUER;

			info->Issuer = certificate->Signer.Signature.Issuer;
			header = &certificate->Signer.Header;
			if (header->KeyType == CertificateKeyRSA2048)
				info->Size = sizeof(SignerCert);
			else if (header->KeyType == CertificateKeyECC)
				info->Size = sizeof(SignerCertEcc);
			else
				return ES_INVALID_KEY_TYPE;
			break;
		case ECDSA_SHA1:
			info->Size = sizeof(ECCCert);
			info->Issuer = certificate->Ecc.Signature.Issuer;
			header = &certificate->Ecc.Header;
			break;
		default:
			return ES_INVALID_SIGNATURE_TYPE;
	}

	info->Name = header->Name;
	return info->Size <= availableSize ? IPC_SUCCESS : ES_UNKNOWN_ISSUER;
}

static bool HasName(const CertificateInfo* certificate, const char* name, CertificateNameType nameType)
{
	char fullName[MAX_ISSUER_LENGTH];

	if (nameType == CompareName)
	{
		return strncmp(name, certificate->Name, MAX_ISSUER_LENGTH) == 0 ||
		       (strncmp(name, "AP", 2) == 0 && strncmp(certificate->Name, "AP", 2) == 0);
	}

	// the names come from the caller, nobody checked if they are terminated
	const int length = snprintf(fullName, sizeof(fullName), "%.64s-%.64s", certificate->Issuer, certificate->Name);
	return length < (int)sizeof(fullName) && strncmp(name, fullName, sizeof(fullName)) == 0;
}

s32 FindCertificate(const char* name, CertificateNameType nameType, const void* certificates, u32 size,
                    CertificateInfo* certificate)
{
	for (u32 offset = 0; offset < size; offset += certificate->Size)
	{
		const s32 ret = ParseCertificate((const Certificate*)((const u8*)certificates + offset), size - offset, certificate);
		if (ret != IPC_SUCCESS)
			return ret;

		if (HasName(certificate, name, nameType))
			return IPC_SUCCESS;
	}

	return ES_UNKNOWN_ISSUER;
}

s32 ReadCertificateStore(void** certificates, u32* size)
{
	return ReadWholeFile(CERTIFICATE_STORE, 0, certificates, size);
}

// A certificate is only added, one with the same name and another size stays.
// IOS also starts a new store when the old one can not be opened for any reason, that would only lose certificates
s32 UpdateCertificateStore(const CertificateInfo* certificate)
{
	CertificateInfo stored;
	u8* store;
	u32 size;

	s32 ret = ReadWholeFile(CERTIFICATE_STORE, certificate->Size, (void**)&store, &size);
	if (ret == FS_ENOENT)
	{
		return CreateAndWriteFile(CERTIFICATE_STORE, 0, ReadWrite, ReadWrite, Read,
		                          (const u8*)certificate->Certificate, certificate->Size);
	}

	if (ret != IPC_SUCCESS)
		return ret;

	if (FindCertificate(certificate->Name, CompareName, store, size, &stored) != IPC_SUCCESS ||
	    stored.Size != certificate->Size)
	{
		memcpy(store + size, certificate->Certificate, certificate->Size);
		ret = CreateAndWriteFile(CERTIFICATE_STORE, 0, ReadWrite, ReadWrite, Read, store, size + certificate->Size);
	}

	FreeBuffer(store);
	return ret;
}
