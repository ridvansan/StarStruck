/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - contents that titles share

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <string.h>

#include "content/shared_content.h"
#include "filesystem/fs.h"
#include "memory.h"
#include "paths.h"
#include "title/title.h"
#include "tmd/tmd.h"

#define SHARED_CONTENT_DIRECTORY "/shared1"

static s32 ReadContentMap(u32 extraEntries, SharedContentEntry** entries, u32* count)
{
	u32 size;
	const s32 ret = ReadWholeFile(SHARED_CONTENT_MAP, extraEntries * sizeof(SharedContentEntry), (void**)entries, &size);
	*count = size / sizeof(SharedContentEntry);
	return ret;
}

static s32 WriteContentMap(const SharedContentEntry* entries, u32 count)
{
	return CreateAndWriteFile(SHARED_CONTENT_MAP, 0, ReadWrite, ReadWrite, NoAccess, (const u8*)entries,
	                          count * sizeof(SharedContentEntry));
}

static u32 GetContentId(const SharedContentEntry* entry)
{
	char name[SHARED_CONTENT_NAME_LENGTH + 1] = { 0 };
	u32 id;

	memcpy(name, entry->Name, sizeof(entry->Name));
	hextou32(name, &id);
	return id;
}

s32 FindSharedContent(const FinalShaHash hash, char* name, u32* nextId)
{
	SharedContentEntry* entries;
	u32 count;

	s32 ret = ReadContentMap(0, &entries, &count);
	if (nextId != NULL)
		*nextId = 0;
	if (ret != IPC_SUCCESS)
		return ret;

	ret = FS_ENOENT;
	for (u32 index = 0; index < count && ret != IPC_SUCCESS; index++)
	{
		if (memcmp(entries[index].Hash, hash, sizeof(FinalShaHash)) != 0)
			continue;

		if (name != NULL)
			memcpy(name, entries[index].Name, sizeof(entries[index].Name));
		ret = IPC_SUCCESS;
	}

	// the entries are sorted, so the first one that is not at its own position leaves a gap before it
	if (nextId != NULL)
	{
		while (*nextId < count && GetContentId(&entries[*nextId]) == *nextId) (*nextId)++;
	}

	FreeBuffer(entries);
	return ret;
}

s32 AddSharedContent(const FinalShaHash hash, u32 id)
{
	SharedContentEntry* entries;
	u32 count;
	char name[SHARED_CONTENT_NAME_LENGTH + 1];

	s32 ret = ReadContentMap(1, &entries, &count);
	if (ret == FS_ENOENT)
	{
		count = 0;
		entries = AllocateBuffer(sizeof(SharedContentEntry));
		ret = entries == NULL ? ES_ENOMEM : IPC_SUCCESS;
	}
	if (ret != IPC_SUCCESS)
		return ret;

	// keep the map sorted, see FindSharedContent
	u32 position = count;
	for (; position > 0 && GetContentId(&entries[position - 1]) > id; position--)
		entries[position] = entries[position - 1];

	snprintf(name, sizeof(name), "%08x", id);
	memcpy(entries[position].Name, name, sizeof(entries[position].Name));
	memcpy(entries[position].Hash, hash, sizeof(FinalShaHash));
	ret = WriteContentMap(entries, count + 1);
	FreeBuffer(entries);
	return ret;
}

// IOS gives as many hashes as there are contents in the directory, even when the map has less and it reads behind it.
// Here only the hashes that exist are given
s32 GetSharedContents(FinalShaHash* hashes, u32* count)
{
	SharedContentEntry* entries;
	char* names;
	u32 nameCount, contentCount = 0, entryCount;

	s32 ret = ReadDirectoryEntries(SHARED_CONTENT_DIRECTORY, &names, &nameCount);
	if (ret != IPC_SUCCESS)
		return ret;

	const char* name = names;
	for (u32 index = 0; index < nameCount; index++, name = GetNextEntry(name))
	{
		if (strstr(name, ".app") != NULL)
			contentCount++;
	}
	FreeBuffer(names);

	if (hashes == NULL)
	{
		*count = contentCount;
		return IPC_SUCCESS;
	}

	ret = ReadContentMap(0, &entries, &entryCount);
	if (ret != IPC_SUCCESS)
		return ret;

	for (u32 index = 0; index < entryCount && index < contentCount && index < *count; index++)
		memcpy(hashes[index], entries[index].Hash, sizeof(FinalShaHash));

	FreeBuffer(entries);
	return IPC_SUCCESS;
}

static bool UsesSharedContent(const TitleMetadata* tmd, const FinalShaHash hash)
{
	for (u32 index = 0; index < tmd->ContentCount; index++)
	{
		const TitleMetadataContent* content = &tmd->Contents[index];
		if ((content->Type & CONTENT_SHARED) != 0 && memcmp(content->Hash, hash, sizeof(FinalShaHash)) == 0)
			return true;
	}

	return false;
}

static s32 CheckSystemTitlesDoNotUse(const FinalShaHash hash)
{
	TitleID* titles;
	u32 count;

	s32 ret = ReadTitles(TITLE_ROOT, &titles, &count);
	for (u32 index = 0; ret == IPC_SUCCESS && index < count; index++)
	{
		TitleMetadata* tmd;
		u32 size;

		if (titles[index].Type != SystemTitle)
			continue;

		ret = ReadStoredTmd(titles[index], &tmd, &size);
		if (ret == FS_ENOENT)
			ret = IPC_SUCCESS;
		else if (ret == IPC_SUCCESS)
			ret = UsesSharedContent(tmd, hash) ? ES_EINVAL : IPC_SUCCESS;
		FreeBuffer(tmd);
	}

	FreeBuffer(titles);
	return ret;
}

s32 DeleteSharedContent(const FinalShaHash hash)
{
	char name[SHARED_CONTENT_NAME_LENGTH];
	char path[MAX_FILE_PATH];
	SharedContentEntry* entries;
	u32 count, keptCount = 0;

	s32 ret = CheckSystemTitlesDoNotUse(hash);
	if (ret == IPC_SUCCESS)
		ret = FindSharedContent(hash, name, NULL);
	if (ret != IPC_SUCCESS)
		return ret;

	snprintf(path, sizeof(path), SHARED_CONTENT_PATH, name);
	ret = DeletePath(path);
	if (ret == IPC_SUCCESS)
		ret = ReadContentMap(0, &entries, &count);
	if (ret != IPC_SUCCESS)
		return ret;

	// this is also where every other entry goes that has no content anymore
	for (u32 index = 0; index < count; index++)
	{
		snprintf(path, sizeof(path), SHARED_CONTENT_PATH, entries[index].Name);
		if (CheckFileExists(path) != FS_ENOENT)
			entries[keptCount++] = entries[index];
	}

	ret = WriteContentMap(entries, keptCount);
	FreeBuffer(entries);
	return ret;
}
