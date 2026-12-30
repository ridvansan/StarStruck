/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - reading the contents of titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <fs/types.h>
#include <ios/ipc.h>

#include "es_types.h"

void InitContentHandles(void);

// The path of a content, a shared content has to be in the content map
s32 GetContentPath(const TitleMetadata* tmd, const TitleMetadataContent* content, char path[MAX_FILE_PATH]);

// Opens a content for a user. The handle that is returned only works for the functions below, not for FS
s32 OpenContentFile(const TitleMetadata* tmd, u32 index, u32 userId);

// ioctlv 0x09: a content of the active title
s32 OpenContent(u32 userId, u32 index);
// ioctlv 0x24: a content of any title that the active title is allowed to use
s32 OpenTitleContent(u32 userId, TitleID title, const TicketView* view, u32 index);
// ioctlv 0x0A, 0x23 and 0x0B
s32 ReadContent(u32 userId, u32 handle, void* data, u32 size);
s32 SeekContent(u32 userId, u32 handle, s32 offset, SeekMode mode);
s32 CloseContent(u32 userId, u32 handle);
