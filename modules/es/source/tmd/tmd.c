/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - title metadata

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <string.h>

#include "content/shared_content.h"
#include "crypto/crypto.h"
#include "filesystem/fs.h"
#include "launch/active_title.h"
#include "memory.h"
#include "paths.h"
#include "tmd/tmd.h"

bool IsTmd(const void* data, u32 size)
{
	const TitleMetadata* tmd = data;
	return size >= offsetof(TitleMetadata, Contents) && tmd->ContentCount <= MAX_CONTENT_COUNT &&
	       size == GetTmdSize(tmd);
}

s32 CopyTmd(const void* data, u32 size, TitleMetadata** tmd)
{
	*tmd = NULL;
	if (size < offsetof(TitleMetadata, Contents) || size > sizeof(TitleMetadata))
		return ES_EINVAL;

	TitleMetadata* copy = AllocateBuffer(size);
	if (copy == NULL)
		return ES_ENOMEM;

	memcpy(copy, data, size);
	if (!IsTmd(copy, size))
	{
		FreeBuffer(copy);
		return ES_EINVAL;
	}

	*tmd = copy;
	return IPC_SUCCESS;
}

const TitleMetadataContent* FindContentById(const TitleMetadata* tmd, u32 contentId)
{
	for (u32 index = 0; index < tmd->ContentCount; index++)
	{
		if (tmd->Contents[index].ContentId == contentId)
			return &tmd->Contents[index];
	}

	return NULL;
}

const TitleMetadataContent* FindContentByIndex(const TitleMetadata* tmd, u32 contentIndex)
{
	for (u32 index = 0; index < tmd->ContentCount; index++)
	{
		if (tmd->Contents[index].Index == contentIndex)
			return &tmd->Contents[index];
	}

	return NULL;
}

s32 ReadTmdFile(const char* path, TitleMetadata** tmd, u32* size)
{
	const s32 ret = ReadWholeFile(path, 0, (void**)tmd, size);
	if (ret != IPC_SUCCESS)
		return ret;

	// everything else trusts the number of contents, so a broken file has to stop here
	if (*size < offsetof(TitleMetadata, Contents) || (*tmd)->ContentCount > MAX_CONTENT_COUNT || *size < GetTmdSize(*tmd))
	{
		FreeBuffer(*tmd);
		*tmd = NULL;
		return ES_EINVAL;
	}

	return IPC_SUCCESS;
}

s32 ReadStoredTmd(TitleID title, TitleMetadata** tmd, u32* size)
{
	char path[MAX_FILE_PATH];
	snprintf(path, sizeof(path), TITLE_TMD_PATH, title.Type, title.Id);
	return ReadTmdFile(path, tmd, size);
}

static s32 ReturnData(const void* data, u32 dataSize, void* output, u32* size)
{
	if (output == NULL)
	{
		*size = dataSize;
		return IPC_SUCCESS;
	}

	if (*size < dataSize)
		return ES_EINVAL;

	memcpy(output, data, dataSize);
	return IPC_SUCCESS;
}

s32 GetStoredTmd(TitleID title, void* output, u32* size)
{
	TitleMetadata* tmd;
	u32 tmdSize;

	s32 ret = ReadStoredTmd(title, &tmd, &tmdSize);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = ReturnData(tmd, tmdSize, output, size);
	FreeBuffer(tmd);
	return ret;
}

s32 GetStoredTmdView(TitleID title, TitleMetadataView* output, u32* size)
{
	TitleMetadata* tmd;
	u32 tmdSize;

	s32 ret = ReadStoredTmd(title, &tmd, &tmdSize);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = GenerateTmdView(tmd, output, size);
	FreeBuffer(tmd);
	return ret;
}

s32 GenerateTmdView(const TitleMetadata* tmd, TitleMetadataView* output, u32* size)
{
	if (tmd == NULL)
		tmd = ActiveTitle.Tmd;
	if (tmd == NULL)
		return ES_EINVAL;

	const u32 viewSize =
	    (u32)offsetof(TitleMetadataView, Contents) + tmd->ContentCount * (u32)sizeof(TitleMetadataViewContent);
	if (output == NULL)
	{
		*size = viewSize;
		return IPC_SUCCESS;
	}

	if (*size < viewSize)
		return ES_EINVAL;

	memset(output, 0, offsetof(TitleMetadataView, Contents));
	output->Version = tmd->Version;
	output->RequiredSystem = tmd->RequiredSystem;
	output->Title = tmd->Title;
	output->TitleFlags = tmd->TitleFlags;
	output->GroupId = tmd->GroupId;
	memcpy(output->Unknown, (const u8*)tmd + offsetof(TitleMetadata, Padding), sizeof(output->Unknown));
	output->TitleVersion = tmd->TitleVersion;
	output->ContentCount = tmd->ContentCount;
	for (u32 index = 0; index < tmd->ContentCount; index++)
	{
		output->Contents[index].ContentId = tmd->Contents[index].ContentId;
		output->Contents[index].Index = tmd->Contents[index].Index;
		output->Contents[index].Type = tmd->Contents[index].Type;
		output->Contents[index].Size = tmd->Contents[index].Size;
	}

	return IPC_SUCCESS;
}

s32 GetActiveTitleTmd(void* output, u32* size)
{
	const TitleMetadata* tmd = ActiveTitle.Tmd;
	return tmd == NULL ? ES_EINVAL : ReturnData(tmd, GetTmdSize(tmd), output, size);
}

static s32 CheckContentExists(TitleID title, const TitleMetadataContent* content)
{
	char path[MAX_FILE_PATH];

	if ((content->Type & CONTENT_SHARED) != 0)
		return FindSharedContent(content->Hash, NULL, NULL);

	snprintf(path, sizeof(path), TITLE_CONTENT_PATH, title.Type, title.Id, content->ContentId);
	return CheckFileExists(path);
}

// A content that is missing is left out. Any other error does not stop the list, the last one is returned with it
static s32 GetExistingContents(const TitleMetadata* tmd, u32* contentIds, u32* count)
{
	const u32 maxCount = *count;
	u32 existingCount = 0;
	s32 ret = IPC_SUCCESS;

	for (u32 index = 0; index < tmd->ContentCount; index++)
	{
		const s32 result = CheckContentExists(tmd->Title, &tmd->Contents[index]);
		if (result != IPC_SUCCESS)
		{
			if (result != FS_ENOENT)
				ret = result;
			continue;
		}

		if (contentIds != NULL)
		{
			if (existingCount == maxCount)
				return ES_EINVAL;
			contentIds[existingCount] = tmd->Contents[index].ContentId;
		}
		existingCount++;
	}

	*count = existingCount;
	return ret;
}

s32 GetTitleContents(TitleID title, u32* contentIds, u32* count)
{
	TitleMetadata* tmd;
	u32 size;

	s32 ret = ReadStoredTmd(title, &tmd, &size);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = GetExistingContents(tmd, contentIds, count);
	FreeBuffer(tmd);
	return ret;
}

s32 GetTmdContents(const void* data, u32 size, u32* contentIds, u32* count)
{
	TitleMetadata* tmd;

	s32 ret = CopyTmd(data, size, &tmd);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = VerifyContainerWithStore(TmdContainer, tmd, size, true);
	if (ret == IPC_SUCCESS)
		ret = GetExistingContents(tmd, contentIds, count);

	FreeBuffer(tmd);
	return ret;
}
