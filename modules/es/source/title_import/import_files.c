/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the files of a title that is being imported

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
#include "title_import/import_files.h"
#include "tmd/tmd.h"

#define TMD_NAME "title.tmd"

s32 PrepareImport(const TitleMetadata* tmd)
{
	char importPath[MAX_FILE_PATH], path[MAX_FILE_PATH];

	s32 ret = CreateTitleDirectories(tmd->Title, tmd->GroupId);
	if (ret != IPC_SUCCESS)
		return ret;

	snprintf(importPath, sizeof(importPath), IMPORT_CONTENT_DIRECTORY, tmd->Title.Type, tmd->Title.Id);
	ret = CreateDirectoryRecursive(importPath, 0, ReadWrite, ReadWrite, NoAccess);
	if (ret != IPC_SUCCESS)
		return ret;

	snprintf(path, sizeof(path), TITLE_TMD_PATH, tmd->Title.Type, tmd->Title.Id);
	ret = CheckFileExists(path);
	if (ret != IPC_SUCCESS)
		return ret == FS_ENOENT ? IPC_SUCCESS : ret;

	snprintf(path, sizeof(path), TITLE_CONTENT_DIRECTORY, tmd->Title.Type, tmd->Title.Id);
	return RenamePath(path, importPath);
}

static bool IsFileOfTitle(const TitleMetadata* tmd, const char* name)
{
	char contentName[MAX_FILE_SIZE + 1];

	if (strcmp(name, TMD_NAME) == 0)
		return true;

	for (u32 index = 0; index < tmd->ContentCount; index++)
	{
		if ((tmd->Contents[index].Type & CONTENT_SHARED) != 0)
			continue;

		snprintf(contentName, sizeof(contentName), "%08x.app", tmd->Contents[index].ContentId);
		if (strcmp(name, contentName) == 0)
			return true;
	}

	return false;
}

static s32 DeleteUnusedFiles(const TitleMetadata* tmd, const char* directory)
{
	char* names;
	u32 count;

	s32 ret = ReadDirectoryEntries(directory, &names, &count);
	const char* name = names;
	for (u32 index = 0; ret == IPC_SUCCESS && index < count; index++, name = GetNextEntry(name))
	{
		if (!IsFileOfTitle(tmd, name))
			ret = DeleteFileOfDirectory(directory, name);
	}

	FreeBuffer(names);
	return ret;
}

static s32 DeleteImportDirectory(TitleID title)
{
	char path[MAX_FILE_PATH];

	snprintf(path, sizeof(path), IMPORT_DIRECTORY, title.Type, title.Id);
	const s32 ret = DeletePath(path);
	if (ret != IPC_SUCCESS && ret != FS_ENOENT)
		return ret;

	*strrchr(path, '/') = '\0';
	return DeleteDirectoryIfEmpty(path);
}

s32 CommitImport(const TitleMetadata* tmd)
{
	char importPath[MAX_FILE_PATH], path[MAX_FILE_PATH];

	snprintf(importPath, sizeof(importPath), IMPORT_CONTENT_DIRECTORY, tmd->Title.Type, tmd->Title.Id);
	snprintf(path, sizeof(path), TITLE_CONTENT_DIRECTORY, tmd->Title.Type, tmd->Title.Id);
	s32 ret = DeleteUnusedFiles(tmd, importPath);
	if (ret == IPC_SUCCESS)
		ret = RenamePath(importPath, path);
	if (ret == IPC_SUCCESS)
		ret = DeleteImportDirectory(tmd->Title);

	return ret;
}

s32 RollbackImport(TitleID title)
{
	char path[MAX_FILE_PATH];
	TitleMetadata* tmd;
	u32 size;

	DeletePath(TEMPORARY_TMD_PATH);
	snprintf(path, sizeof(path), IMPORT_TMD_PATH, title.Type, title.Id);
	s32 ret = ReadTmdFile(path, &tmd, &size);
	if (ret == IPC_SUCCESS)
		ret = CommitImport(tmd);
	else if (ret == FS_ENOENT)
		ret = DeleteImportDirectory(title);

	FreeBuffer(tmd);
	return ret;
}

void FinishStaleImports(void)
{
	TitleID* titles;
	u32 count;

	// a title that fails should not keep the others from being finished
	if (ReadTitles(IMPORT_ROOT, &titles, &count) != IPC_SUCCESS)
		return;

	for (u32 index = 0; index < count; index++) RollbackImport(titles[index]);

	FreeBuffer(titles);
}

s32 CheckRequiredContents(const TitleMetadata* tmd)
{
	char path[MAX_FILE_PATH];

	for (u32 index = 0; index < tmd->ContentCount; index++)
	{
		const TitleMetadataContent* content = &tmd->Contents[index];
		if ((content->Type & CONTENT_OPTIONAL) != 0)
			continue;

		s32 ret;
		if ((content->Type & CONTENT_SHARED) != 0)
			ret = FindSharedContent(content->Hash, NULL, NULL);
		else
		{
			snprintf(path, sizeof(path), IMPORT_CONTENT_PATH, tmd->Title.Type, tmd->Title.Id, content->ContentId);
			ret = CheckFileExists(path);
		}

		if (ret != IPC_SUCCESS)
			return ES_EINVAL;
	}

	return IPC_SUCCESS;
}
