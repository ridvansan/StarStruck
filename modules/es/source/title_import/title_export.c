/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - exporting titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/syscalls.h>
#include <string.h>

#include "content/content.h"
#include "crypto/crypto.h"
#include "filesystem/fs.h"
#include "memory.h"
#include "title/title_id.h"
#include "title_import/title_export.h"
#include "tmd/tmd.h"

#define BUFFER_SIZE       0x4000
#define EXPORT_BLOCK_SIZE 0x20

s32 StartTitleExport(TitleTransfer* transfer, TitleID title, void* output, u32 size)
{
	// whatever was being imported is lost, IOS does not check that either
	ResetTitleTransfer(transfer);
	if (IsProtectedTitle(title))
		return ES_EINVAL;

	s32 ret = ReadStoredTmd(title, &transfer->Tmd, &transfer->TmdSize);
	if (ret == IPC_SUCCESS && size < transfer->TmdSize)
		ret = ES_EINVAL;
	if (ret == IPC_SUCCESS)
		ret = VerifyContainerWithStore(TmdContainer, transfer->Tmd, transfer->TmdSize, true);
	if (ret == IPC_SUCCESS)
		ret = SelectBackupKey(transfer->Tmd, &transfer->KeyHandle);

	if (ret == IPC_SUCCESS)
		memcpy(output, transfer->Tmd, transfer->TmdSize);
	else
		ResetTitleTransfer(transfer);
	return ret;
}

s32 FinishTitleExport(TitleTransfer* transfer)
{
	// IOS bug: a content that is still open stays open
	ResetTitleTransfer(transfer);
	return IPC_SUCCESS;
}

s32 StartContentExport(TitleTransfer* transfer, TitleID title, u32 contentId)
{
	ResetContentTransfer(transfer);
	s32 ret = StartContentTransfer(transfer, title, contentId);
	if (ret == IPC_SUCCESS)
		ret = OpenContentFile(transfer->Tmd, transfer->Content.Info->Index, ES_USER_ID);

	if (ret < 0)
		ResetTitleTransfer(transfer);
	else
		transfer->Content.Handle = ret;
	return ret;
}

static bool IsExporting(const TitleTransfer* transfer, u32 handle)
{
	return transfer->Tmd != NULL && transfer->Content.Info != NULL && transfer->Content.Handle == (s32)handle;
}

static s32 ExportData(TitleTransfer* transfer, u8* buffer, u8* data, u32 size)
{
	while (size > 0)
	{
		const u32 readSize = size < BUFFER_SIZE ? size : BUFFER_SIZE;
		// IOS bug: the last block is always written completely, even when there is less room for it.
		// IOS fills it with whatever was in its memory, here it is filled with zeroes
		const u32 blocksSize = (readSize + EXPORT_BLOCK_SIZE - 1) & ~(EXPORT_BLOCK_SIZE - 1u);

		memset(buffer, 0, blocksSize);
		s32 ret = ReadContent(ES_USER_ID, (u32)transfer->Content.Handle, buffer, readSize);
		if (ret < 0)
			return ret;

		ret = OSIOSCEncrypt(transfer->KeyHandle, transfer->Content.Iv.Block, buffer, blocksSize, buffer);
		if (ret != IPC_SUCCESS)
			return ret;

		memcpy(data, buffer, blocksSize);
		data += readSize;
		size -= readSize;
	}

	return IPC_SUCCESS;
}

// With a handle of something else IOS closes whatever is behind it, for a handle that can not exist that is memory of ES
s32 ExportContentData(TitleTransfer* transfer, u32 handle, void* data, u32 size)
{
	if (!IsExporting(transfer, handle) || size == 0)
		return ES_EINVAL;

	u8* buffer = AllocateBuffer(BUFFER_SIZE);
	if (buffer == NULL)
		return ES_ENOMEM;

	const s32 ret = ExportData(transfer, buffer, data, size);
	FreeBuffer(buffer);
	return ret;
}

s32 FinishContentExport(TitleTransfer* transfer, u32 handle)
{
	if (!IsExporting(transfer, handle))
		return ES_EINVAL;

	ResetContentTransfer(transfer);
	return CloseContent(ES_USER_ID, handle);
}
