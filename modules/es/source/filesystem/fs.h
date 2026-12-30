/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - files of the nand

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <fs/errors.h>
#include <fs/fs.h>
#include <fs/types.h>

#include "es_types.h"

// ES itself, nothing on the nand is protected from this user
#define ES_USER_ID  0
#define ES_GROUP_ID 0

// Reads a whole file into a new buffer that has room for extraSize more bytes. The buffer has to be freed with FreeBuffer
s32 ReadWholeFile(const char* path, u32 extraSize, void** data, u32* size);
// These replace a file in /tmp. The first one returns the file to write to
s32 OpenTemporaryFile(const char* path);
s32 CreateTemporaryFile(const char* path, const void* data, u32 size);
s32 CheckFileExists(const char* path);

// The user id of a title. A title that has none gets one
s32 GetTitleUserId(TitleID title, u32* userId);

s32 DeleteFileOfDirectory(const char* directory, const char* name);
// Deletes a directory and the directories it is in, as long as they are empty. The first directory of the path always stays
s32 DeleteDirectoryIfEmpty(const char* path);

// The names in a directory, one after the other and all of them terminated. The buffer has to be freed with FreeBuffer
s32 ReadDirectoryEntries(const char* path, char** entries, u32* count);
const char* GetNextEntry(const char* entry);
