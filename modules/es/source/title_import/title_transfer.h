/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the import or export of a title

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/sha.h>

#include "crypto/crypto.h"
#include "es_types.h"

#define SHA_BLOCK_SIZE 0x40

// The content that is being imported or exported
typedef struct
{
	// blocks that are not complete, in the first one is encrypted data of the ppc and in the second one what has to be hashed
	u8 PendingData[SHA_BLOCK_SIZE] ALIGNED(SHA_BLOCK_SIZE);
	u8 PendingHashData[SHA_BLOCK_SIZE] ALIGNED(SHA_BLOCK_SIZE);
	EngineBlock Iv;
	IOSCHashContext HashContext;
	u32 PendingSize;
	u32 PendingHashSize;
	const TitleMetadataContent* Info; // NULL when no content is open
	s32 Handle;                       // the file of an import, or the content handle of an export
	u32 FileId;                       // the name of the temporary file
	u64 ProcessedSize;
	s32 Result; // the first error, a content can not be finished after that
} ContentTransfer;

// Every user of ES has one of these, so there is only one import or export at a time for a user
typedef struct
{
	ContentTransfer Content;
	TitleMetadata* Tmd; // NULL when there is no import or export
	u32 TmdSize;
	u32 KeyHandle;
} TitleTransfer;

void InitTitleTransfer(TitleTransfer* transfer);
// Forgets about the import or export. What is already on the nand stays there
void ResetTitleTransfer(TitleTransfer* transfer);

// Selects the content and prepares its IV
s32 StartContentTransfer(TitleTransfer* transfer, TitleID title, u32 contentId);
void ResetContentTransfer(TitleTransfer* transfer);

// Titles are exported with a key that only this console has
s32 SelectBackupKey(const TitleMetadata* tmd, u32* handle);
