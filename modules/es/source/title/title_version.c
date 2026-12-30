/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - which versions of a title can be used

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/syscalls.h>

#include "filesystem/fs.h"
#include "memory.h"
#include "ticket/ticket.h"
#include "title/title_id.h"
#include "title/title_version.h"
#include "tmd/tmd.h"

static s32 CheckDowngrade(const TitleMetadata* tmd)
{
	TitleMetadata* installedTmd;
	u32 size;

	const s32 ret = ReadStoredTmd(tmd->Title, &installedTmd, &size);
	if (ret != IPC_SUCCESS)
		return ret == FS_ENOENT ? IPC_SUCCESS : ret;

	// only the system titles look at the minor version
	const u16 mask = IsProtectedTitle(tmd->Title) ? 0xFFFF : 0xFF00;
	const bool isDowngrade = (tmd->TitleVersion & mask) < (installedTmd->TitleVersion & mask);
	FreeBuffer(installedTmd);
	return isDowngrade ? ES_VERSION_DOWNGRADE : IPC_SUCCESS;
}

// A system menu without its IOS would never start again
static s32 CheckRequiredIos(TitleID ios)
{
	TitleMetadata* tmd;
	u32 ticketCount = 0, contentCount = 0, size;

	s32 ret = GetTicketViews(ios, NULL, &ticketCount);
	if (ret != IPC_SUCCESS)
		return ret;
	if (ticketCount == 0)
		return ES_REQUIRED_IOS_MISSING;

	ret = ReadStoredTmd(ios, &tmd, &size);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = GetTitleContents(ios, NULL, &contentCount);
	if (ret == IPC_SUCCESS && contentCount != tmd->ContentCount)
		ret = ES_REQUIRED_IOS_BROKEN;

	FreeBuffer(tmd);
	return ret;
}

s32 CheckBoot2Version(const TitleMetadata* tmd)
{
	u32 version = 0;

	const s32 ret = OSGetIOSCData(KEYRING_CONST_BOOT2_VERSION, &version);
	if (ret != IPC_SUCCESS)
		return ret;

	return tmd->RequiredSystem.Type != 0 || tmd->RequiredSystem.Id > version ? ES_BOOT2_TOO_OLD : IPC_SUCCESS;
}

s32 CheckTitleVersions(const TitleMetadata* tmd)
{
	const s32 ret = CheckDowngrade(tmd);
	if (ret != IPC_SUCCESS)
		return ret;

	if (IsSystemMenu(tmd->Title))
		return CheckRequiredIos(tmd->RequiredSystem);

	if (IsKernelTitle(tmd->Title) && tmd->Title.Id <= LastIosTitleId)
		return CheckBoot2Version(tmd);

	return IPC_SUCCESS;
}
