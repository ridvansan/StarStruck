/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - installing the contents of titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "content/shared_content.h"
#include "crypto/crypto.h"
#include "filesystem/fs.h"
#include "memory.h"
#include "paths.h"
#include "title_import/title_import.h"

#define BUFFER_SIZE 0x4000

static bool IsShared(const ContentTransfer* content)
{
	return (content->Info->Type & CONTENT_SHARED) != 0;
}

void CloseContentImport(TitleTransfer* transfer)
{
	char path[MAX_FILE_PATH];

	if (transfer->Content.Info == NULL)
		return;

	if (transfer->Content.Handle >= 0)
	{
		OSCloseFD(transfer->Content.Handle);
		snprintf(path, sizeof(path), TEMPORARY_CONTENT_PATH, transfer->Content.FileId);
		DeletePath(path);
	}

	ResetContentTransfer(transfer);
}

static s32 OpenContentImport(ContentTransfer* content)
{
	char path[MAX_FILE_PATH];

	content->FileId = content->Info->ContentId;
	if (IsShared(content))
	{
		// FS can not give a file another name when it moves, so it already needs the one that it will have
		const s32 ret = FindSharedContent(content->Info->Hash, NULL, &content->FileId);
		if (ret != IPC_SUCCESS && ret != FS_ENOENT)
			return ret;
	}

	snprintf(path, sizeof(path), TEMPORARY_CONTENT_PATH, content->FileId);
	return OpenTemporaryFile(path);
}

s32 StartContentImport(TitleTransfer* transfer, TitleID title, u32 contentId)
{
	ContentTransfer* content = &transfer->Content;

	s32 ret = StartContentTransfer(transfer, title, contentId);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = OSIOSCGenerateHash(&content->HashContext, NULL, 0, InitShaState, NULL);
	if (ret == IPC_SUCCESS)
		ret = OpenContentImport(content);

	if (ret < 0)
		ResetContentTransfer(transfer);
	else
		content->Handle = ret;

	return ret;
}

// The hash can only be calculated in whole blocks, the rest has to wait for more data or for the end
static s32 HashContentData(ContentTransfer* content, const u8* data, u32 size)
{
	const u32 blocksSize = size & ~(SHA_BLOCK_SIZE - 1u);

	content->PendingHashSize = size - blocksSize;
	memcpy(content->PendingHashData, data + blocksSize, content->PendingHashSize);
	return blocksSize == 0 ? IPC_SUCCESS :
	                         OSIOSCGenerateHash(&content->HashContext, data, blocksSize, ContributeShaState, NULL);
}

// Decrypts and stores some blocks. The size of a content does not have to be a whole number of blocks,
// what comes behind its end is ignored
static s32 WriteContentData(TitleTransfer* transfer, u8* data, u32 size)
{
	ContentTransfer* content = &transfer->Content;
	const u64 remainingSize = content->Info->Size - content->ProcessedSize;
	const u32 usedSize = remainingSize < size ? (u32)remainingSize : size;

	if (usedSize == 0)
		return IPC_SUCCESS;

	s32 ret = OSIOSCDecrypt(transfer->KeyHandle, content->Iv.Block, data, size, data);
	if (ret == IPC_SUCCESS)
		ret = HashContentData(content, data, usedSize);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = WriteFile(content->Handle, data, usedSize);
	if (ret != (s32)usedSize)
		return ret < 0 ? ret : IOS_EIO;

	content->ProcessedSize += usedSize;
	return IPC_SUCCESS;
}

static s32 ImportData(TitleTransfer* transfer, u8* buffer, const u8* data, u32 size)
{
	ContentTransfer* content = &transfer->Content;
	s32 ret = IPC_SUCCESS;

	while (ret == IPC_SUCCESS && size > 0)
	{
		const u32 maxSize = BUFFER_SIZE - content->PendingSize;
		const u32 newSize = size < maxSize ? size : maxSize;
		const u32 bufferSize = content->PendingSize + newSize;
		const u32 blocksSize = bufferSize & ~(SHA_BLOCK_SIZE - 1u);

		memcpy(buffer, content->PendingData, content->PendingSize);
		memcpy(buffer + content->PendingSize, data, newSize);
		content->PendingSize = bufferSize - blocksSize;
		memcpy(content->PendingData, buffer + blocksSize, content->PendingSize);

		if (blocksSize != 0)
			ret = WriteContentData(transfer, buffer, blocksSize);
		data += newSize;
		size -= newSize;
	}

	return ret;
}

s32 ImportContentData(TitleTransfer* transfer, s32 handle, const void* data, u32 size)
{
	ContentTransfer* content = &transfer->Content;

	if (transfer->Tmd == NULL || content->Info == NULL || content->Handle != handle)
		return ES_EINVAL;

	if (content->Result != IPC_SUCCESS)
		return content->Result;

	u8* buffer = AllocateBuffer(BUFFER_SIZE);
	content->Result = buffer == NULL ? ES_ENOMEM : ImportData(transfer, buffer, data, size);
	FreeBuffer(buffer);
	return content->Result;
}

// The rest of the content has to be whole blocks of the aes engine
static s32 WritePendingData(TitleTransfer* transfer)
{
	ContentTransfer* content = &transfer->Content;
	const u32 size = content->PendingSize;

	content->PendingSize = 0;
	return size == 0 ? IPC_SUCCESS : WriteContentData(transfer, content->PendingData, size);
}

static s32 CheckContentHash(ContentTransfer* content)
{
	FinalShaHash hash;

	const s32 ret = OSIOSCGenerateHash(&content->HashContext, content->PendingHashData,
	                                   content->PendingHashSize, FinalizeShaState, hash);
	if (ret != IPC_SUCCESS)
		return ret;

	return memcmp(hash, content->Info->Hash, sizeof(hash)) == 0 ? IPC_SUCCESS : ES_HASH_MISMATCH;
}

static s32 InstallContent(const TitleTransfer* transfer)
{
	const ContentTransfer* content = &transfer->Content;
	char temporaryPath[MAX_FILE_PATH], path[MAX_FILE_PATH], name[9];

	snprintf(temporaryPath, sizeof(temporaryPath), TEMPORARY_CONTENT_PATH, content->FileId);
	if (!IsShared(content))
	{
		snprintf(path, sizeof(path), IMPORT_CONTENT_PATH, transfer->Tmd->Title.Type, transfer->Tmd->Title.Id,
		         content->FileId);
		return RenamePath(temporaryPath, path);
	}

	// another title can have installed the same content
	u32 nextId;
	s32 ret = FindSharedContent(content->Info->Hash, NULL, &nextId);
	if (ret == IPC_SUCCESS)
		return DeletePath(temporaryPath);
	if (ret != FS_ENOENT)
		return ret;

	snprintf(name, sizeof(name), "%08x", nextId);
	snprintf(path, sizeof(path), SHARED_CONTENT_PATH, name);
	ret = RenamePath(temporaryPath, path);
	return ret == IPC_SUCCESS ? AddSharedContent(content->Info->Hash, nextId) : ret;
}

s32 FinishContentImport(TitleTransfer* transfer, s32 handle)
{
	ContentTransfer* content = &transfer->Content;

	if (transfer->Tmd == NULL || content->Info == NULL || content->Handle != handle)
		return ES_EINVAL;

	s32 ret = content->Result;
	if (ret == IPC_SUCCESS)
		ret = WritePendingData(transfer);
	if (ret == IPC_SUCCESS)
		ret = CheckContentHash(content);
	if (ret == IPC_SUCCESS)
	{
		// FS can not move a file that is open
		ret = OSCloseFD(content->Handle);
		content->Handle = -1;
	}
	if (ret == IPC_SUCCESS)
		ret = InstallContent(transfer);

	CloseContentImport(transfer);
	return ret;
}
