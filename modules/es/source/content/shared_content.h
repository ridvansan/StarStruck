/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - contents that titles share

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// Finds a content by its hash, FS_ENOENT when there is none. name gets its name, that has 8 characters and is not terminated.
// nextId gets the first number that is free as the name of a new content. Both can be NULL
s32 FindSharedContent(const FinalShaHash hash, char* name, u32* nextId);
s32 AddSharedContent(const FinalShaHash hash, u32 id);

// ioctlv 0x36 and 0x37. When hashes is NULL they are only counted
s32 GetSharedContents(FinalShaHash* hashes, u32* count);
// ioctlv 0x38: deletes a content that no system title uses
s32 DeleteSharedContent(const FinalShaHash hash);
