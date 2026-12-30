/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the titles that are installed

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// "/title/00000001/00000002/data"
#define DATA_DIRECTORY_LENGTH 0x1E

// Every title that has a directory in TITLE_ROOT or IMPORT_ROOT. The list has to be freed with FreeBuffer
s32 ReadTitles(const char* root, TitleID** titles, u32* count);
// ioctlv 0x0E and 0x0F. When titles is NULL they are only counted
s32 GetTitles(TitleID* titles, u32* count);
// ioctlv 0x0C and 0x0D: the same, for titles that have a ticket
s32 GetOwnedTitles(TitleID* titles, u32* count);

// ioctlv 0x1D
void GetDataDirectory(TitleID title, char path[DATA_DIRECTORY_LENGTH]);
// Creates the directory of a title and the one for its data, that belongs to the title
s32 CreateTitleDirectories(TitleID title, u16 groupId);

bool CanDeleteTitle(TitleID title);
// ioctlv 0x17: deletes everything but the ticket
s32 DeleteTitle(TitleID title);
// ioctlv 0x22: deletes all contents, the tmd and the data stay
s32 DeleteTitleContents(TitleID title);
// ioctlv 0x3E
s32 DeleteTitleContent(TitleID title, u32 contentId);

// ioctlv 0x21: the ppc becomes the user of another title. Only the system menu can do that
s32 SetUserToTitle(u32 userId, TitleID title);
