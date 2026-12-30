/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	certificate - the signatures and certificates that iosc and es work with

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

// Every signed thing (certificate, ticket, tmd) starts with a signature and the name of the certificate that signed it.
// The signature covers everything from the issuer on

#define MAX_ISSUER_LENGTH 64

typedef enum
{
	RSA4096_SHA1 = 0x10000,
	RSA2048_SHA1 = 0x10001,
	ECDSA_SHA1 = 0x10002,
} SignatureType;

typedef struct
{
	u32 Type;
	u8 Signature[0x200];
	u8 Padding[60];
	char Issuer[MAX_ISSUER_LENGTH];
} SignatureRSA4096;
CHECK_SIZE(SignatureRSA4096, 0x280);
CHECK_OFFSET(SignatureRSA4096, 0x240, Issuer);

typedef struct
{
	u32 Type;
	u8 Signature[0x100];
	u8 Padding[60];
	char Issuer[MAX_ISSUER_LENGTH];
} SignatureRSA2048;
CHECK_SIZE(SignatureRSA2048, 0x180);
CHECK_OFFSET(SignatureRSA2048, 0x140, Issuer);

typedef struct
{
	u32 Type;
	u8 Signature[60];
	u8 Padding[64];
	char Issuer[MAX_ISSUER_LENGTH];
} SignatureECDSA;
CHECK_SIZE(SignatureECDSA, 0xC0);
CHECK_OFFSET(SignatureECDSA, 0x80, Issuer);

typedef enum
{
	CertificateKeyRSA4096 = 0,
	CertificateKeyRSA2048 = 1,
	CertificateKeyECC = 2,
} CertificateKeyType;

typedef struct
{
	u32 KeyType;
	char Name[64];
	u32 KeyId;
} CertificateHeader;
CHECK_SIZE(CertificateHeader, 0x48);

typedef struct
{
	u8 Modulus[0x100];
	u8 Exponent[4];
	u8 Padding[0x34];
} CertificatePublicKeyRSA2048;
CHECK_SIZE(CertificatePublicKeyRSA2048, 0x138);

typedef struct
{
	u8 Point[60];
	u8 Padding[60];
} CertificatePublicKeyECC;
CHECK_SIZE(CertificatePublicKeyECC, 0x78);

// CA: signed by the root key
typedef struct
{
	SignatureRSA4096 Signature;
	CertificateHeader Header;
	CertificatePublicKeyRSA2048 PublicKey;
} CACert;
CHECK_SIZE(CACert, 0x400);
CHECK_OFFSET(CACert, 0x2C8, PublicKey);

// CP (tmd) and XS (ticket): signed by a CA
typedef struct
{
	SignatureRSA2048 Signature;
	CertificateHeader Header;
	CertificatePublicKeyRSA2048 PublicKey;
} SignerCert;
CHECK_SIZE(SignerCert, 0x300);
CHECK_OFFSET(SignerCert, 0x1C8, PublicKey);

// MS: signed by a CA, signs the certificates of the consoles
typedef struct
{
	SignatureRSA2048 Signature;
	CertificateHeader Header;
	CertificatePublicKeyECC PublicKey;
} SignerCertEcc;
CHECK_SIZE(SignerCertEcc, 0x240);
CHECK_OFFSET(SignerCertEcc, 0x1C8, PublicKey);

// NG: a console, signed by an MS. AP: a title on a console, signed by the NG of the console
typedef struct
{
	SignatureECDSA Signature;
	CertificateHeader Header;
	CertificatePublicKeyECC PublicKey;
} ECCCert;
CHECK_SIZE(ECCCert, 0x180);
CHECK_OFFSET(ECCCert, 0x108, PublicKey);

typedef union
{
	u32 SignatureType;
	CACert Ca;
	SignerCert Signer;
	SignerCertEcc SignerEcc;
	ECCCert Ecc;
} Certificate;
CHECK_SIZE(Certificate, 0x400);
