/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	software_engines - what the aes and sha engines of the Wii do, in software

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/aes.h>
#include <ios/sha.h>

// data and output can be the same. The iv is updated so the next call goes on where this one ended
void SoftwareAesEncrypt(const AESBlock key, AESBlock iv, const void* data, u32 size, void* output);
void SoftwareAesDecrypt(const AESBlock key, AESBlock iv, const void* data, u32 size, void* output);

// adds whole blocks to the hash, or anything with FinalizeShaState
void SoftwareSha1(ShaContext* context, ShaCommandType command, const void* data, u32 size, FinalShaHash hash);
