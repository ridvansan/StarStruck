/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the titles that are installed

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <string.h>

#include "filesystem/fs.h"
#include "launch/active_title.h"
#include "memory.h"
#include "paths.h"
#include "title/title.h"
#include "title/title_id.h"
#include "tmd/tmd.h"

typedef struct
{
	TitleID* Titles; // NULL to only count them
	u32 MaxCount;
	u32 Count;
} TitleList;

static bool IsTicketFile(const char* name)
{
	return strstr(name, ".tik") != NULL || strstr(name, ".tv1") != NULL;
}

static s32 AddTitlesOfType(const char* root, u32 type, bool ticketsOnly, TitleList* list)
{
	char path[MAX_FILE_PATH];
	char* names;
	u32 nameCount;

	snprintf(path, sizeof(path), "%s/%08x", root, type);
	s32 ret = ReadDirectoryEntries(path, &names, &nameCount);
	if (ret != IPC_SUCCESS)
		return ret;

	const char* name = names;
	for (u32 index = 0; index < nameCount; index++, name = GetNextEntry(name))
	{
		if (ticketsOnly && !IsTicketFile(name))
			continue;

		if (list->Titles != NULL)
		{
			if (list->Count == list->MaxCount)
			{
				ret = ES_EINVAL;
				break;
			}

			TitleID title = { .Type = type };
			hextou32(name, &title.Id);
			list->Titles[list->Count] = title;
		}
		list->Count++;
	}

	FreeBuffer(names);
	return ret;
}

// The names of the directories are the titles. Nothing checks if there really is something in them
static s32 ListTitles(const char* root, bool ticketsOnly, TitleList* list)
{
	char* types;
	u32 typeCount;

	s32 ret = ReadDirectoryEntries(root, &types, &typeCount);
	const char* name = types;
	for (u32 index = 0; ret == IPC_SUCCESS && index < typeCount; index++, name = GetNextEntry(name))
	{
		u32 type;
		hextou32(name, &type);
		ret = AddTitlesOfType(root, type, ticketsOnly, list);
	}

	FreeBuffer(types);
	return ret;
}

s32 ReadTitles(const char* root, TitleID** titles, u32* count)
{
	TitleList list = { 0 };

	*titles = NULL;
	*count = 0;
	s32 ret = ListTitles(root, false, &list);
	if (ret != IPC_SUCCESS || list.Count == 0)
		return ret;

	list = (TitleList){ .Titles = AllocateBuffer(list.Count * sizeof(TitleID)), .MaxCount = list.Count };
	if (list.Titles == NULL)
		return ES_ENOMEM;

	ret = ListTitles(root, false, &list);
	if (ret != IPC_SUCCESS)
	{
		FreeBuffer(list.Titles);
		return ret;
	}

	*titles = list.Titles;
	*count = list.Count;
	return IPC_SUCCESS;
}

static s32 GetTitleList(const char* root, bool ticketsOnly, TitleID* titles, u32 maxCount, u32* count)
{
	TitleList list = { .Titles = titles, .MaxCount = maxCount };

	const s32 ret = ListTitles(root, ticketsOnly, &list);
	if (ret == IPC_SUCCESS && titles == NULL)
		*count = list.Count;

	return ret;
}

s32 GetTitles(TitleID* titles, u32* count)
{
	// IOS bug: one title more than there is room for still gets written, only the one after that is an error
	return GetTitleList(TITLE_ROOT, false, titles, *count + 1, count);
}

s32 GetOwnedTitles(TitleID* titles, u32* count)
{
	// IOS bug: the count is ignored, every title gets written
	return GetTitleList(TICKET_ROOT, true, titles, (u32)-1, count);
}

void GetDataDirectory(TitleID title, char path[DATA_DIRECTORY_LENGTH])
{
	snprintf(path, DATA_DIRECTORY_LENGTH, TITLE_DATA_DIRECTORY, title.Type, title.Id);
}

s32 CreateTitleDirectories(TitleID title, u16 groupId)
{
	char path[MAX_FILE_PATH];
	u32 userId;

	snprintf(path, sizeof(path), TITLE_DIRECTORY, title.Type, title.Id);
	s32 ret = CreateDirectoryRecursive(path, 0, ReadWrite, ReadWrite, Read);
	if (ret != IPC_SUCCESS)
		return ret;

	GetDataDirectory(title, path);
	ret = CreateDirectory(path, 0, ReadWrite, NoAccess, NoAccess);
	if (ret == IPC_SUCCESS || ret == FS_EEXIST)
		ret = GetTitleUserId(title, &userId);
	if (ret == IPC_SUCCESS)
		ret = SetAttributes(path, userId, groupId, 0, ReadWrite, NoAccess, NoAccess);

	return ret;
}

bool CanDeleteTitle(TitleID title)
{
	return !IsProtectedTitle(title);
}

s32 DeleteTitle(TitleID title)
{
	char path[MAX_FILE_PATH];

	if (!CanDeleteTitle(title))
		return ES_EINVAL;

	snprintf(path, sizeof(path), TITLE_DIRECTORY, title.Type, title.Id);
	const s32 ret = DeletePath(path);
	if (ret != IPC_SUCCESS)
		return ret;

	*strrchr(path, '/') = '\0';
	return DeleteDirectoryIfEmpty(path);
}

s32 DeleteTitleContents(TitleID title)
{
	char directory[MAX_FILE_PATH];
	char* names;
	u32 count;

	if (!CanDeleteTitle(title))
		return ES_EINVAL;

	snprintf(directory, sizeof(directory), TITLE_CONTENT_DIRECTORY, title.Type, title.Id);
	s32 ret = ReadDirectoryEntries(directory, &names, &count);
	const char* name = names;
	for (u32 index = 0; ret == IPC_SUCCESS && index < count; index++, name = GetNextEntry(name))
	{
		if (strstr(name, "app") != NULL)
			ret = DeleteFileOfDirectory(directory, name);
	}

	FreeBuffer(names);
	return ret;
}

s32 DeleteTitleContent(TitleID title, u32 contentId)
{
	char path[MAX_FILE_PATH];

	if (!CanDeleteTitle(title))
		return ES_EINVAL;

	snprintf(path, sizeof(path), TITLE_CONTENT_PATH, title.Type, title.Id, contentId);
	return DeletePath(path);
}

s32 SetUserToTitle(u32 userId, TitleID title)
{
	const TitleID systemMenu = { SystemTitle, SystemMenuTitleId };
	TitleMetadata* tmd;
	u32 systemMenuUserId, size;

	s32 ret = GetTitleUserId(systemMenu, &systemMenuUserId);
	if (ret != IPC_SUCCESS)
		return ret;

	if (userId != systemMenuUserId)
		return ES_EINVAL;

	ret = ReadStoredTmd(title, &tmd, &size);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = SetPpcUser(title, tmd->GroupId);
	FreeBuffer(tmd);
	return ret;
}
