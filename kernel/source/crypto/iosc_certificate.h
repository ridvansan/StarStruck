/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_certificate - checks and creates certificates

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/certificate.h>

// checks the signature of a certificate with the key of the signer and puts the key of the certificate in publicKeyHandle.
// The certificate has to be 0x40 aligned for the sha engine
s32 ImportCertificate(const Certificate* certificate, u32 signerHandle, u32 publicKeyHandle);
// the NG certificate of this console, signed by Nintendo in the factory
s32 CreateDeviceCertificate(ECCCert* certificate);
// an AP certificate for a key, signed by this console
s32 CreateCertificate(u32 privateKeyHandle, const char* name, ECCCert* certificate);
