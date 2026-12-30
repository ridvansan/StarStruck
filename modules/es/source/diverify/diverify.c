/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - checking the title of a disc

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "crypto/crypto.h"
#include "diverify/diverify.h"
#include "filesystem/fs.h"
#include "launch/active_title.h"
#include "launch/launch_file.h"
#include "launch/startup.h"
#include "memory.h"
#include "paths.h"
#include "ticket/ticket.h"
#include "title/title.h"
#include "title/title_id.h"
#include "tmd/tmd.h"

// an IOS that is older than this does not know the file of the disc
#define LAST_IOS_WITHOUT_DISC_FILE 0x1B

static bool KnowsDiscFile(TitleID ios)
{
	return ios.Type > SystemTitle ||
	       (ios.Type == SystemTitle && ios.Id > LAST_IOS_WITHOUT_DISC_FILE && ios.Id != LastIosTitleId);
}

// The game starts with another IOS, that has to give it the same rights
static s32 GiveRightsToDisc(void)
{
	TicketView view;
	bool wasFirst;

	s32 ret = ApplyActiveTitleRights(false);
	if (ret == IPC_SUCCESS)
		ret = GiveRightsToFirstDisc(ActiveTitle.Tmd, &wasFirst);
	if (ret != IPC_SUCCESS || wasFirst || !KnowsDiscFile(ActiveTitle.Tmd->RequiredSystem))
		return ret;

	GenerateTicketView(ActiveTitle.Ticket, &view);
	return CreateLaunchFile(DISC_FILE, ActiveTitle.Tmd->Title, &view, ActiveTitle.Tmd);
}

// A disc has the same directories as any other title, but the only file is its tmd
static s32 InstallDiscTitle(const TitleMetadata* tmd)
{
	char path[MAX_FILE_PATH];

	s32 ret = CreateTitleDirectories(tmd->Title, tmd->GroupId);
	if (ret != IPC_SUCCESS)
		return ret;

	snprintf(path, sizeof(path), TITLE_TMD_PATH, tmd->Title.Type, tmd->Title.Id);
	ret = CheckFileExists(path);
	if (ret != FS_ENOENT)
		return ret;

	*strrchr(path, '/') = '\0';
	ret = CreateDirectory(path, 0, ReadWrite, ReadWrite, NoAccess);
	if (ret != IPC_SUCCESS && ret != FS_EEXIST)
		return ret;

	ret = CreateTemporaryFile(TEMPORARY_TMD_PATH, tmd, GetTmdSize(tmd));
	if (ret != IPC_SUCCESS)
		return ret;

	snprintf(path, sizeof(path), TITLE_TMD_PATH, tmd->Title.Type, tmd->Title.Id);
	return RenamePath(TEMPORARY_TMD_PATH, path);
}

static s32 ActivateDiscTitle(void)
{
	const TitleMetadata* tmd = ActiveTitle.Tmd;

	s32 ret = GiveRightsToDisc();
	if (ret != IPC_SUCCESS || IsProtectedTitle(tmd->Title))
		return ret;

	ret = InstallDiscTitle(tmd);
	return ret == IPC_SUCCESS ? SetPpcUser(tmd->Title, tmd->GroupId) : ret;
}

static s32 CreateDiscKey(const Ticketv0* ticket, u32* handle)
{
	s32 ret = CreateKey(PrivateKey, AES_128, handle);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCSetOwnership(*handle, 1u << DI_USER_ID);
	if (ret == IPC_SUCCESS)
		ret = ImportTitleKey(ticket, *handle);

	return ret;
}

// Takes over the ticket. It is only the active title when everything worked
static s32 VerifyDiscTitle(Ticketv0* ticket, const void* tmdData, u32 tmdSize, const void* certificates,
                           u32 certificatesSize, DiscInformation* information)
{
	TitleMetadata* tmd;
	u32 key = NO_KEY;

	ResetActiveTitle();
	s32 ret = CopyTmd(tmdData, tmdSize, &tmd);
	if (ret == IPC_SUCCESS && !IsSameTitle(ticket->Title, tmd->Title))
		ret = ES_EINVAL;
	if (ret == IPC_SUCCESS)
	{
		ret = VerifyContainer(TicketContainer, ticket, sizeof(Ticketv0), certificates, certificatesSize, false, NO_KEY);
	}
	if (ret == IPC_SUCCESS)
		ret = VerifyContainer(TmdContainer, tmd, tmdSize, certificates, certificatesSize, false, NO_KEY);
	if (ret == IPC_SUCCESS)
		ret = CreateDiscKey(ticket, &key);
	if (ret != IPC_SUCCESS)
	{
		DeleteKey(&key);
		FreeBuffer(ticket);
		FreeBuffer(tmd);
		return ret;
	}

	SetActiveTitle(ticket, tmd);
	ret = ActivateDiscTitle();
	if (ret != IPC_SUCCESS)
	{
		DeleteKey(&key);
		ResetActiveTitle();
		return ret;
	}

	information->KeyHandle = key;
	for (u32 index = 0; index < tmd->ContentCount; index++)
		memcpy(information->Hashes[index], tmd->Contents[index].Hash, sizeof(FinalShaHash));

	return IPC_SUCCESS;
}

s32 VerifyDisc(const Ticketv0* ticketData, const void* tmd, u32 tmdSize, const void* certificates,
               u32 certificatesSize, DiscInformation* information)
{
	Ticketv0* ticket = AllocateBuffer(sizeof(Ticketv0));
	if (ticket == NULL)
		return ES_ENOMEM;

	memcpy(ticket, ticketData, sizeof(Ticketv0));
	return VerifyDiscTitle(ticket, tmd, tmdSize, certificates, certificatesSize, information);
}

s32 VerifyDiscWithView(const TicketView* view, const void* tmd, u32 tmdSize, const void* certificates,
                       u32 certificatesSize, DiscInformation* information)
{
	Ticketv0* ticket;

	const s32 ret = FindTicketById(view->Title, view->TicketId, &ticket);
	return ret == IPC_SUCCESS ? VerifyDiscTitle(ticket, tmd, tmdSize, certificates, certificatesSize, information) : ret;
}
