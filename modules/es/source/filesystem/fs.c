/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - files of the nand

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "filesystem/fs.h"
#include "memory.h"

#define UID_FILE            "/sys/uid.sys"
#define SYSTEM_MENU_USER_ID 0x1000

s32 ReadWholeFile(const char* path, u32 extraSize, void** data, u32* size)
{
	FileStatistics stats ALIGNED(0x20);
	void* buffer = NULL;

	*data = NULL;
	*size = 0;
	const s32 fd = OpenFile(path, Read);
	if (fd < 0)
		return fd;

	s32 ret = GetFileStats(fd, &stats);
	if (ret != IPC_SUCCESS)
		goto close;

	// there is no such thing as an empty buffer
	ret = ES_ENOMEM;
	buffer = AllocateBuffer(stats.FileLength + extraSize + 1);
	if (buffer == NULL)
		goto close;

	ret = ReadFile(fd, buffer, stats.FileLength);
	if (ret == (s32)stats.FileLength)
	{
		*data = buffer;
		*size = stats.FileLength;
		ret = IPC_SUCCESS;
	}
	else
	{
		FreeBuffer(buffer);
		ret = IOS_SHORT_READ;
	}

close:
	OSCloseFD(fd);
	return ret;
}

s32 OpenTemporaryFile(const char* path)
{
	DeletePath(path);
	const s32 ret = CreateFile(path, 0, ReadWrite, ReadWrite, NoAccess);
	return ret == IPC_SUCCESS ? OpenFile(path, ReadWrite) : ret;
}

s32 CreateTemporaryFile(const char* path, const void* data, u32 size)
{
	const s32 fd = OpenTemporaryFile(path);
	if (fd < 0)
		return fd;

	const s32 written = WriteFile(fd, data, size);
	const s32 ret = OSCloseFD(fd);
	return written == (s32)size ? ret : IOS_EIO;
}

s32 CheckFileExists(const char* path)
{
	const s32 fd = OpenFile(path, Read);
	return fd < 0 ? fd : OSCloseFD(fd);
}

s32 GetTitleUserId(TitleID title, u32* userId)
{
	TitleUIDEntry* entries;
	u32 size;

	s32 ret = ReadWholeFile(UID_FILE, sizeof(TitleUIDEntry), (void**)&entries, &size);
	if (ret == FS_ENOENT)
	{
		// IOS bug: whatever the title is, the first one to ask is told that it is the system menu
		const TitleUIDEntry systemMenu ALIGNED(0x20) = { { SystemTitle, SystemMenuTitleId }, SYSTEM_MENU_USER_ID };
		*userId = SYSTEM_MENU_USER_ID;
		return CreateAndWriteFile(UID_FILE, 0, ReadWrite, ReadWrite, NoAccess, (const u8*)&systemMenu, sizeof(systemMenu));
	}

	if (ret != IPC_SUCCESS)
		return ret;

	const u32 count = size / sizeof(TitleUIDEntry);
	for (u32 index = 0; index < count; index++)
	{
		if (entries[index].Title.Type != title.Type || entries[index].Title.Id != title.Id)
			continue;

		*userId = entries[index].UserId;
		goto cleanup;
	}

	// the next one is only based on the last entry. For an empty file IOS uses whatever was on its stack
	entries[count].Title = title;
	entries[count].UserId = count == 0 ? SYSTEM_MENU_USER_ID : entries[count - 1].UserId + 1;
	ret = CreateAndWriteFile(UID_FILE, 0, ReadWrite, ReadWrite, NoAccess, (const u8*)entries,
	                         (count + 1) * sizeof(TitleUIDEntry));
	if (ret == IPC_SUCCESS)
		*userId = entries[count].UserId;

cleanup:
	FreeBuffer(entries);
	return ret;
}

s32 DeleteFileOfDirectory(const char* directory, const char* name)
{
	char path[MAX_FILE_PATH];
	const int length = snprintf(path, sizeof(path), "%s/%s", directory, name);
	return length < (int)sizeof(path) ? DeletePath(path) : FS_EINVAL;
}

s32 DeleteDirectoryIfEmpty(const char* path)
{
	char directory[MAX_FILE_PATH];
	strlcpy(directory, path, sizeof(directory));

	for (char* separator = strrchr(directory, '/'); separator != NULL && separator != directory;
	     separator = strrchr(directory, '/'))
	{
		u32 count = 0;
		s32 ret = ReadDirectory(directory, NULL, &count);
		if (ret == FS_ENOENT || (ret == IPC_SUCCESS && count != 0))
			return IPC_SUCCESS;

		if (ret == IPC_SUCCESS)
			ret = DeletePath(directory);
		if (ret != IPC_SUCCESS)
			return ret;

		*separator = '\0';
	}

	return IPC_SUCCESS;
}

s32 ReadDirectoryEntries(const char* path, char** entries, u32* count)
{
	*entries = NULL;
	*count = 0;
	s32 ret = ReadDirectory(path, NULL, count);
	if (ret != IPC_SUCCESS || *count == 0)
		return ret;

	char* buffer = AllocateBuffer(*count * (MAX_FILE_SIZE + 1));
	if (buffer == NULL)
		return ES_ENOMEM;

	ret = ReadDirectory(path, buffer, count);
	if (ret == IPC_SUCCESS)
		*entries = buffer;
	else
		FreeBuffer(buffer);

	return ret;
}

const char* GetNextEntry(const char* entry)
{
	return entry + strlen(entry) + 1;
}
