/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - finding and storing certificates

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/certificate.h>

typedef struct
{
	const Certificate* Certificate;
	u32 Size;
	const char* Issuer;
	const char* Name;
} CertificateInfo;

typedef enum
{
	CompareName,     // "CP00000004", every certificate of a title ("AP") matches any other
	CompareFullName, // with the names of its issuers: "Root-CA00000001-CP00000004"
} CertificateNameType;

// Finds a certificate in a list of certificates that are stored one after the other
s32 FindCertificate(const char* name, CertificateNameType nameType, const void* certificates, u32 size,
                    CertificateInfo* certificate);

// All certificates that were ever needed are kept in /sys/cert.sys. The buffer has to be freed with FreeBuffer
s32 ReadCertificateStore(void** certificates, u32* size);
s32 UpdateCertificateStore(const CertificateInfo* certificate);
