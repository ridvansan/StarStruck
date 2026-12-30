/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - signatures, keys and the crypto commands

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "crypto/certificates.h"
#include "crypto/crypto.h"
#include "filesystem/fs.h"
#include "launch/active_title.h"
#include "memory.h"

#define ACTIVE_TITLE_USER 0xF
#define ECC_ISSUER_OFFSET offsetof(SignatureECDSA, Issuer)
#define RSA_ISSUER_OFFSET offsetof(SignatureRSA2048, Issuer)

s32 CreateKey(KeyType type, KeySubtype subtype, u32* handle)
{
	const s32 ret = OSIOSCCreateObject(handle, type, subtype);
	if (ret != IPC_SUCCESS)
		*handle = NO_KEY;

	return ret;
}

void DeleteKey(u32* handle)
{
	// the first ones are the keys of the console
	if (*handle != NO_KEY && *handle >= KEYRING_CUSTOM_START_INDEX)
		OSIOSCDeleteObject(*handle);

	*handle = NO_KEY;
}

// The ppc only has to align its data to a cache line, the sha engine wants more
static s32 GetAlignedData(const void* data, u32 size, const void** alignedData, void** copy)
{
	*copy = NULL;
	*alignedData = data;
	if (IsEngineAligned(data))
		return IPC_SUCCESS;

	*copy = AllocateBuffer(size + 1);
	if (*copy == NULL)
		return ES_ENOMEM;

	memcpy(*copy, data, size);
	*alignedData = *copy;
	return IPC_SUCCESS;
}

s32 HashData(const void* data, u32 size, FinalShaHash hash)
{
	IOSCHashContext context;
	const void* alignedData;
	void* copy;

	s32 ret = GetAlignedData(data, size, &alignedData, &copy);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = OSIOSCGenerateHash(&context, NULL, 0, InitShaState, hash);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCGenerateHash(&context, alignedData, size, FinalizeShaState, hash);

	FreeBuffer(copy);
	return ret;
}

static s32 ImportCertificate(const CertificateInfo* certificate, u32 signerHandle, u32 publicKeyHandle)
{
	const void* alignedData;
	void* copy;

	s32 ret = GetAlignedData(certificate->Certificate, certificate->Size, &alignedData, &copy);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = OSIOSCImportCertificate(alignedData, signerHandle, publicKeyHandle);
	FreeBuffer(copy);
	return ret;
}

s32 VerifyContainer(ContainerType type, const void* container, u32 size, const void* certificates,
                    u32 certificatesSize, bool updateStore, u32 deviceHandle)
{
	static const char signerPrefixes[][3] = {
		[TmdContainer] = "CP",
		[TicketContainer] = "XS",
		[DeviceCertificateContainer] = "MS",
	};
	const bool isDevice = type == DeviceCertificateContainer;
	const u32 signedOffset = isDevice ? ECC_ISSUER_OFFSET : RSA_ISSUER_OFFSET;
	const char* issuer = (const char*)container + signedOffset;
	CertificateInfo signer, ca;
	u32 caHandle = NO_KEY, verifyHandle = NO_KEY;
	FinalShaHash hash;

	if (type > DeviceCertificateContainer || size < signedOffset + MAX_ISSUER_LENGTH ||
	    ((u32)certificates & (sizeof(u32) - 1)) != 0)
		return ES_EINVAL;

	s32 ret = FindCertificate(issuer, CompareFullName, certificates, certificatesSize, &signer);
	if (ret == IPC_SUCCESS)
		ret = FindCertificate(signer.Issuer, CompareFullName, certificates, certificatesSize, &ca);
	if (ret != IPC_SUCCESS)
		return ret;

	if (strncmp(signer.Name, signerPrefixes[type], 2) != 0)
		return ES_EINVAL;

	ret = CreateKey(PublicKey, RSA_2048, &caHandle);
	if (ret == IPC_SUCCESS)
		ret = ImportCertificate(&ca, RSA4096_ROOTKEY, caHandle);
	if (ret == IPC_SUCCESS)
		ret = CreateKey(PublicKey, isDevice ? ECC_233 : RSA_2048, &verifyHandle);
	if (ret == IPC_SUCCESS)
		ret = ImportCertificate(&signer, caHandle, verifyHandle);
	if (ret == IPC_SUCCESS)
		ret = HashData(issuer, size - signedOffset, hash);
	// the signature is behind its type, whatever the type is
	if (ret == IPC_SUCCESS)
		ret = OSIOSCVerifyPublicKeySign(hash, sizeof(hash), verifyHandle, (const u8*)container + sizeof(u32));

	if (ret == IPC_SUCCESS && updateStore)
	{
		ret = UpdateCertificateStore(&signer);
		if (ret == IPC_SUCCESS)
			ret = UpdateCertificateStore(&ca);
	}

	if (ret == IPC_SUCCESS && isDevice && deviceHandle != NO_KEY)
	{
		const CertificateInfo device = { .Certificate = container, .Size = size };
		ret = ImportCertificate(&device, verifyHandle, deviceHandle);
	}

	DeleteKey(&verifyHandle);
	DeleteKey(&caHandle);
	return ret;
}

s32 VerifyContainerWithStore(ContainerType type, const void* container, u32 size, bool updateStore)
{
	void* certificates;
	u32 certificatesSize;

	s32 ret = ReadCertificateStore(&certificates, &certificatesSize);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = VerifyContainer(type, container, size, certificates, certificatesSize, updateStore, NO_KEY);
	FreeBuffer(certificates);
	return ret;
}

s32 ImportTitleKey(const Ticketv0* ticket, u32 handle)
{
	static const u8 commonKeys[] = { KEYRING_CONST_OTP_COMMON_KEY, KEYRING_CONST_EEPROM_COMMON_KEY };
	EngineBlock iv = { 0 }, titleKey = { 0 };

	if (ticket->CommonKeyIndex >= ARRAY_LENGTH(commonKeys))
		return ES_INVALID_TICKET;

	memcpy(iv.Block, &ticket->Title, sizeof(ticket->Title));
	memcpy(titleKey.Block, ticket->TitleKey, sizeof(ticket->TitleKey));
	return OSIOSCImportSecretKey(handle, NO_KEY, commonKeys[ticket->CommonKeyIndex], IOSC_SECRET_ENCRYPTED,
	                             NULL, iv.Block, titleKey.Block);
}

static s32 CheckKeyPermissions(u32 userId, u32 keyHandle)
{
	u32 owners = 0;
	s32 ret = OSIOSCGetOwnership(keyHandle, &owners);
	if (ret != IPC_SUCCESS)
		return ret;

	// the user of the active title counts as the process of the ppc
	if (ActiveTitle.Ticket != NULL)
	{
		u32 titleUserId = 0;
		ret = GetTitleUserId(ActiveTitle.Ticket->Title, &titleUserId);
		if (ret != IPC_SUCCESS)
			return ret;

		if (titleUserId == userId)
			userId = ACTIVE_TITLE_USER;
	}

	const u32 user = userId < 32 ? 1u << userId : 0;
	return keyHandle == KEYRING_CONST_SD_PRIVATE_KEY || (owners & user) != 0 ? IPC_SUCCESS : ES_EINVAL;
}

s32 EncryptWithKey(u32 userId, u32 keyHandle, void* iv, const void* input, u32 size, void* output)
{
	const s32 ret = CheckKeyPermissions(userId, keyHandle);
	return ret == IPC_SUCCESS ? OSIOSCEncrypt(keyHandle, iv, input, size, output) : ret;
}

s32 DecryptWithKey(u32 userId, u32 keyHandle, void* iv, const void* input, u32 size, void* output)
{
	const s32 ret = CheckKeyPermissions(userId, keyHandle);
	return ret == IPC_SUCCESS ? OSIOSCDecrypt(keyHandle, iv, input, size, output) : ret;
}

s32 SignData(const void* data, u32 size, void* signature, ECCCert* certificate)
{
	const TitleMetadata* tmd = ActiveTitle.Tmd;
	char name[MAX_ISSUER_LENGTH] = { 0 };
	u32 handle = NO_KEY;
	FinalShaHash hash;

	if (!IsEngineAligned(data) || tmd == NULL)
		return ES_EINVAL;

	s32 ret = CreateKey(PrivateKey, ECC_233, &handle);
	if (ret != IPC_SUCCESS)
		return ret;

	snprintf(name, sizeof(name), "AP%08x%08x", tmd->Title.Type, tmd->Title.Id);
	ret = OSIOSCGenerateKey(handle);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCGenerateCertificate(handle, name, certificate);
	if (ret == IPC_SUCCESS)
		ret = HashData(data, size, hash);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCGeneratePublicKeySign(hash, sizeof(hash), handle, signature);

	DeleteKey(&handle);
	return ret;
}

// The issuer of a title is "Root-CA-MS-NG", the last one is the console
static void GetConsoleName(const char* issuer, char name[MAX_ISSUER_LENGTH])
{
	u32 length = 0;

	for (u32 index = 0; index < MAX_ISSUER_LENGTH - 1 && issuer[index] != '\0'; index++)
	{
		if (issuer[index] == '-')
			length = 0;
		else
			name[length++] = issuer[index];
	}
	name[length] = '\0';
}

static s32 VerifyTitleSignature(const CertificateInfo* title, const CertificateInfo* console, const void* data,
                                u32 size, const void* signature, const void* certificates, u32 certificatesSize)
{
	u32 consoleHandle = NO_KEY, titleHandle = NO_KEY;
	FinalShaHash hash;

	s32 ret = CreateKey(PublicKey, ECC_233, &consoleHandle);
	if (ret == IPC_SUCCESS)
	{
		ret = VerifyContainer(DeviceCertificateContainer, console->Certificate, console->Size, certificates,
		                      certificatesSize, false, consoleHandle);
	}
	if (ret == IPC_SUCCESS)
		ret = CreateKey(PublicKey, ECC_233, &titleHandle);
	if (ret == IPC_SUCCESS)
		ret = ImportCertificate(title, consoleHandle, titleHandle);
	if (ret == IPC_SUCCESS)
		ret = HashData(data, size, hash);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCVerifyPublicKeySign(hash, sizeof(hash), titleHandle, signature);

	DeleteKey(&titleHandle);
	DeleteKey(&consoleHandle);
	return ret;
}

s32 VerifySignedData(const void* data, u32 size, const void* signature, const void* certificates, u32 certificatesSize)
{
	CertificateInfo title, console;
	char consoleName[MAX_ISSUER_LENGTH];

	// the ppc can still change its memory while the certificates are checked, so use a copy
	void* copy = AllocateBuffer(certificatesSize + 1);
	if (copy == NULL)
		return ES_ENOMEM;

	memcpy(copy, certificates, certificatesSize);
	s32 ret = FindCertificate("AP", CompareName, copy, certificatesSize, &title);
	if (ret == IPC_SUCCESS)
	{
		GetConsoleName(title.Issuer, consoleName);
		ret = FindCertificate(consoleName, CompareName, copy, certificatesSize, &console);
	}
	if (ret == IPC_SUCCESS)
		ret = VerifyTitleSignature(&title, &console, data, size, signature, copy, certificatesSize);

	FreeBuffer(copy);
	return ret;
}

s32 HasKoreanKey(void)
{
	// what the aes engine makes of 16 bytes of 0xFF with a key of zeroes
	static const u8 emptyKeyResult[] = { 0x3F, 0x5B, 0x8C, 0xC9, 0xEA, 0x85, 0x5A, 0x0A,
		                                 0xFA, 0x73, 0x47, 0xD2, 0x3E, 0x8D, 0x66, 0x4E };
	EngineBlock iv = { 0 }, data;

	memset(&data, 0xFF, sizeof(data));
	const s32 ret = OSIOSCEncrypt(KEYRING_CONST_EEPROM_COMMON_KEY, iv.Block, data.Block, sizeof(data.Block), data.Block);
	if (ret != IPC_SUCCESS)
		return ret;

	// IOS also knows the result of the real key and returns ES_NO_KOREAN_KEY for everything else. That result is only in IOS
	// (0x2010D03C of IOS58), so here every other key is taken for the real one
	return memcmp(data.Block, emptyKeyResult, sizeof(emptyKeyResult)) == 0 ? ES_EMPTY_KOREAN_KEY : IPC_SUCCESS;
}
