/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - installing titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>

#include "crypto/crypto.h"
#include "filesystem/fs.h"
#include "memory.h"
#include "paths.h"
#include "ticket/ticket.h"
#include "title/title_id.h"
#include "title/title_version.h"
#include "title_import/import_files.h"
#include "title_import/title_import.h"
#include "tmd/tmd.h"

static s32 ImportKeyOfTicket(TitleTransfer* transfer)
{
	Ticketv0* ticket;

	s32 ret = FindUsableTicket(transfer->Tmd->Title, &ticket);
	if (ret == IPC_SUCCESS)
		ret = VerifyContainerWithStore(TicketContainer, ticket, sizeof(Ticketv0), false);
	if (ret == IPC_SUCCESS)
		ret = CreateKey(PrivateKey, AES_128, &transfer->KeyHandle);
	if (ret == IPC_SUCCESS)
		ret = ImportTitleKey(ticket, transfer->KeyHandle);

	FreeBuffer(ticket);
	return ret;
}

// The version is compared with what is installed, so an import that was never finished has to go first
static s32 CheckImport(const TitleMetadata* tmd)
{
	const s32 ret = RollbackImport(tmd->Title);
	return ret == IPC_SUCCESS ? CheckTitleVersions(tmd) : ret;
}

static s32 CreateImportFiles(const TitleTransfer* transfer)
{
	const s32 ret = PrepareImport(transfer->Tmd);
	if (ret != IPC_SUCCESS)
		return ret;

	// IOS bug: there is only one name for this file, so 2 users of ES can not import a title at the same time
	return CreateTemporaryFile(TEMPORARY_TMD_PATH, transfer->Tmd, transfer->TmdSize);
}

static s32 SetTransferTmd(TitleTransfer* transfer, const void* tmd, u32 tmdSize)
{
	ResetTitleTransfer(transfer);
	transfer->TmdSize = tmdSize;
	return CopyTmd(tmd, tmdSize, &transfer->Tmd);
}

s32 StartTitleImport(TitleTransfer* transfer, const void* tmd, u32 tmdSize, const void* certificates, u32 certificatesSize)
{
	s32 ret = SetTransferTmd(transfer, tmd, tmdSize);
	if (ret == IPC_SUCCESS && IsSameTitle(transfer->Tmd->Title, (TitleID){ SystemTitle, Boot2TitleId }))
		ret = ES_EINVAL;
	if (ret == IPC_SUCCESS)
	{
		ret = VerifyContainer(TmdContainer, transfer->Tmd, tmdSize, certificates, certificatesSize, true, NO_KEY);
	}
	if (ret == IPC_SUCCESS)
		ret = CheckImport(transfer->Tmd);
	if (ret == IPC_SUCCESS)
		ret = ImportKeyOfTicket(transfer);
	if (ret == IPC_SUCCESS)
		ret = CreateImportFiles(transfer);

	if (ret != IPC_SUCCESS)
		ResetTitleTransfer(transfer);
	return ret;
}

s32 StartTitleReimport(TitleTransfer* transfer, const void* tmd, u32 tmdSize)
{
	s32 ret = SetTransferTmd(transfer, tmd, tmdSize);
	if (ret == IPC_SUCCESS && IsProtectedTitle(transfer->Tmd->Title))
		ret = ES_EINVAL;
	if (ret == IPC_SUCCESS)
		ret = VerifyContainerWithStore(TmdContainer, transfer->Tmd, tmdSize, true);
	if (ret == IPC_SUCCESS)
		ret = CheckImport(transfer->Tmd);
	if (ret == IPC_SUCCESS)
		ret = SelectBackupKey(transfer->Tmd, &transfer->KeyHandle);
	if (ret == IPC_SUCCESS)
		ret = CreateImportFiles(transfer);

	if (ret != IPC_SUCCESS)
		ResetTitleTransfer(transfer);
	return ret;
}

s32 FinishTitleImport(TitleTransfer* transfer)
{
	char path[MAX_FILE_PATH];
	const TitleMetadata* tmd = transfer->Tmd;
	s32 ret = tmd != NULL && transfer->Content.Info == NULL ? IPC_SUCCESS : ES_EINVAL;

	if (ret == IPC_SUCCESS && IsProtectedTitle(tmd->Title))
		ret = CheckRequiredContents(tmd);
	if (ret == IPC_SUCCESS)
	{
		snprintf(path, sizeof(path), IMPORT_TMD_PATH, tmd->Title.Type, tmd->Title.Id);
		ret = RenamePath(TEMPORARY_TMD_PATH, path);
		// IOS bug: when the tmd is gone the title is installed without it
		if (ret == FS_ENOENT)
			ret = IPC_SUCCESS;
	}
	if (ret == IPC_SUCCESS)
		ret = CommitImport(tmd);

	CloseContentImport(transfer);
	ResetTitleTransfer(transfer);
	return ret;
}

s32 CancelTitleImport(TitleTransfer* transfer)
{
	s32 ret = IPC_SUCCESS;

	CloseContentImport(transfer);
	if (transfer->Tmd != NULL)
		ret = RollbackImport(transfer->Tmd->Title);

	ResetTitleTransfer(transfer);
	return ret;
}
