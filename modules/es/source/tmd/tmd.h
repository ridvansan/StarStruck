/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - title metadata

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

static inline u32 GetTmdSize(const TitleMetadata* tmd)
{
	return (u32)offsetof(TitleMetadata, Contents) + tmd->ContentCount * (u32)sizeof(TitleMetadataContent);
}

// Is this a tmd of exactly this size
bool IsTmd(const void* data, u32 size);
// Copies a tmd of the ppc, that can change its memory whenever it wants. The copy has to be freed with FreeBuffer
s32 CopyTmd(const void* data, u32 size, TitleMetadata** tmd);

const TitleMetadataContent* FindContentById(const TitleMetadata* tmd, u32 contentId);
const TitleMetadataContent* FindContentByIndex(const TitleMetadata* tmd, u32 index);

// These have to be freed with FreeBuffer
s32 ReadTmdFile(const char* path, TitleMetadata** tmd, u32* size);
// the tmd of an installed title
s32 ReadStoredTmd(TitleID title, TitleMetadata** tmd, u32* size);

// For all of these: when output is NULL only the size is returned, otherwise size has to be the size of output

// ioctlv 0x34 and 0x35
s32 GetStoredTmd(TitleID title, void* output, u32* size);
// ioctlv 0x14 and 0x15
s32 GetStoredTmdView(TitleID title, TitleMetadataView* output, u32* size);
// ioctlv 0x19 and 0x1A: without a tmd it is the view of the active title
s32 GenerateTmdView(const TitleMetadata* tmd, TitleMetadataView* output, u32* size);
// ioctlv 0x39 and 0x3A
s32 GetActiveTitleTmd(void* output, u32* size);

// The contents of a title that are on the nand. When contentIds is NULL they are only counted

// ioctlv 0x10 and 0x11
s32 GetTitleContents(TitleID title, u32* contentIds, u32* count);
// ioctlv 0x32 and 0x33
s32 GetTmdContents(const void* data, u32 size, u32* contentIds, u32* count);
