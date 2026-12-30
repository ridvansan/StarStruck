/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the import or export of a title

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/syscalls.h>
#include <string.h>

#include "launch/active_title.h"
#include "memory.h"
#include "title/title_id.h"
#include "title_import/title_transfer.h"
#include "tmd/tmd.h"

#define NO_CONTENT      -1
#define DLC_TITLE_FLAGS 0x18

void InitTitleTransfer(TitleTransfer* transfer)
{
	memset(transfer, 0, sizeof(TitleTransfer));
	transfer->KeyHandle = NO_KEY;
	transfer->Content.Handle = NO_CONTENT;
}

void ResetTitleTransfer(TitleTransfer* transfer)
{
	DeleteKey(&transfer->KeyHandle);
	FreeBuffer(transfer->Tmd);
	InitTitleTransfer(transfer);
}

s32 StartContentTransfer(TitleTransfer* transfer, TitleID title, u32 contentId)
{
	ContentTransfer* content = &transfer->Content;

	if (transfer->Tmd == NULL || content->Info != NULL || !IsSameTitle(transfer->Tmd->Title, title))
		return ES_EINVAL;

	const TitleMetadataContent* info = FindContentById(transfer->Tmd, contentId);
	if (info == NULL)
		return ES_EINVAL;

	ResetContentTransfer(transfer);
	content->Info = info;
	memcpy(content->Iv.Block, &info->Index, sizeof(info->Index));
	return IPC_SUCCESS;
}

void ResetContentTransfer(TitleTransfer* transfer)
{
	memset(&transfer->Content, 0, sizeof(transfer->Content));
	transfer->Content.Handle = NO_CONTENT;
}

// Some versions of IOS exported these with a key of zeroes. The exports of their downloadable content have to keep working
static bool NeedsZeroKey(const TitleMetadata* tmd)
{
	const u32 id = tmd->Title.Id | 0xFF;
	return (tmd->TitleFlags & DLC_TITLE_FLAGS) == DLC_TITLE_FLAGS && tmd->Title.Type == DLCTitle &&
	       (id == 0x735841FF || (id >= 0x735A41FF && id <= 0x735A48FF));
}

s32 SelectBackupKey(const TitleMetadata* tmd, u32* handle)
{
	static const u8 zeroKey[sizeof(AESBlock)] ALIGNED(0x20) = { 0 };

	// the system menu never had that problem
	const bool isSystemMenu = ActiveTitle.Tmd != NULL && IsSystemMenu(ActiveTitle.Tmd->Title);
	if (isSystemMenu || !NeedsZeroKey(tmd))
	{
		*handle = KEYRING_CONST_OTP_RNG_SEED;
		return IPC_SUCCESS;
	}

	s32 ret = CreateKey(PrivateKey, AES_128, handle);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCImportSecretKey(*handle, NO_KEY, NO_KEY, IOSC_SECRET_NO_PROTECTION, NULL, NULL, zeroKey);
	if (ret != IPC_SUCCESS)
		DeleteKey(handle);

	return ret;
}
