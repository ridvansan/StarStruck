/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - starting titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/syscalls.h>

#include "content/content.h"
#include "filesystem/fs.h"
#include "launch/active_title.h"
#include "launch/launch.h"
#include "launch/launch_file.h"
#include "memory.h"
#include "ticket/limits.h"
#include "ticket/ticket.h"
#include "title/title_id.h"
#include "title/title_version.h"
#include "tmd/tmd.h"

#define GAMECUBE_CLOCK 162

static bool HasContentAccess(const Ticketv0* ticket, u32 index)
{
	return index < sizeof(ticket->ContentAccess) * 8 && (ticket->ContentAccess[index / 8] & (1u << (index % 8))) != 0;
}

// IOS uses the boot index as position in the tmd for the type and the hash. In every tmd that is the same content
static s32 GetBootContentPath(const Ticketv0* ticket, const TitleMetadata* tmd, char path[MAX_FILE_PATH])
{
	const TitleMetadataContent* content = FindContentByIndex(tmd, tmd->BootIndex);
	if (content == NULL)
		return ES_EINVAL;

	if (!HasContentAccess(ticket, content->Index))
		return ES_EACCES;

	const s32 ret = GetContentPath(tmd, content, path);
	return ret == IPC_SUCCESS ? CheckFileExists(path) : ret;
}

static s32 ReadTitle(TitleID title, const TicketView* view, Ticketv0** ticket, TitleMetadata** tmd)
{
	u32 size;

	s32 ret = FindTicketById(title, view->TicketId, ticket);
	if (ret == IPC_SUCCESS)
		ret = ReadStoredTmd(title, tmd, &size);
	if (ret == IPC_SUCCESS && !IsSameTitle((*tmd)->Title, title))
		ret = ES_EINVAL;
	if (ret == IPC_SUCCESS)
		ret = CheckTicketLimits(*ticket);
	if (ret == IPC_SUCCESS && IsKernelTitle(title))
		ret = CheckBoot2Version(*tmd);

	return ret;
}

// The ticket, the tmd and the path of the first content that runs
static s32 LoadActiveTitle(TitleID title, const TicketView* view, char path[MAX_FILE_PATH])
{
	Ticketv0* ticket = NULL;
	TitleMetadata* tmd = NULL;

	ResetActiveTitle();
	s32 ret = ReadTitle(title, view, &ticket, &tmd);
	if (ret == IPC_SUCCESS)
		ret = GetBootContentPath(ticket, tmd, path);

	if (ret == IPC_SUCCESS)
	{
		SetActiveTitle(ticket, tmd);
		return IPC_SUCCESS;
	}

	FreeBuffer(ticket);
	FreeBuffer(tmd);
	return ret;
}

// Was this IOS started to run this title. The file is only good for one time
static bool IsIosReloadedFor(TitleID title)
{
	LaunchInformation* information;

	const s32 ret = ReadLaunchFile(LAUNCH_FILE, false, &information);
	if (ret == FS_ENOENT)
		return false;

	const bool isReloaded = ret == IPC_SUCCESS && IsSameTitle(information->Title, title);
	FreeBuffer(information);
	DeleteLaunchFile(LAUNCH_FILE);
	return isReloaded;
}

static s32 ReloadIosFor(TitleID title, const TicketView* view, TitleID requiredIos)
{
	s32 ret = CreateLaunchFile(LAUNCH_FILE, title, view, NULL);
	if (ret == IPC_SUCCESS)
		ret = LaunchInstalledTitle(requiredIos, true);

	// this only returns when it did not work
	DeleteLaunchFile(LAUNCH_FILE);
	return ret;
}

static s32 StartActiveTitle(const char* path, bool keepPpcStopped)
{
	const TitleMetadata* tmd = ActiveTitle.Tmd;

	s32 ret = SetPpcUser(tmd->Title, tmd->GroupId);
	if (ret == IPC_SUCCESS)
		ret = ApplyActiveTitleRights(true);
	if (ret != IPC_SUCCESS)
		return ret;

	if (IsKernelTitle(tmd->Title))
		return OSLoadKernel(path, keepPpcStopped, (tmd->Title.Id & 0xFF) << 16 | tmd->TitleVersion);

	ret = OSLoadBinary(path);
	return ret == IPC_SUCCESS ? StartTicketLimits(ActiveTitle.Ticket) : ret;
}

s32 LaunchTitle(TitleID title, const TicketView* view, bool keepPpcStopped)
{
	char path[MAX_FILE_PATH];

	s32 ret = LoadActiveTitle(title, view, path);
	if (ret != IPC_SUCCESS)
		return ret;

	if (!IsKernelTitle(title) && !IsIosReloadedFor(title))
		ret = ReloadIosFor(title, view, ActiveTitle.Tmd->RequiredSystem);
	else
		ret = StartActiveTitle(path, keepPpcStopped);

	if (ret != IPC_SUCCESS)
		ResetActiveTitle();
	return ret;
}

s32 LaunchInstalledTitle(TitleID title, bool keepPpcStopped)
{
	u32 count = 0;
	s32 ret = GetTicketViews(title, NULL, &count);
	if (ret != IPC_SUCCESS)
		return ret;
	if (count == 0)
		return ES_NO_TICKET;

	TicketView* views = AllocateBuffer(count * sizeof(TicketView));
	if (views == NULL)
		return ES_ENOMEM;

	ret = GetTicketViews(title, views, &count);
	if (ret == IPC_SUCCESS)
		ret = LaunchTitle(title, &views[0], keepPpcStopped);

	FreeBuffer(views);
	return ret;
}

s32 LaunchBc(void)
{
	// it already runs in GameCube mode
	if (OSGetCoreClock() == GAMECUBE_CLOCK)
		return ES_EINVAL;

	return LaunchInstalledTitle((TitleID){ SystemTitle, BcTitleId }, false);
}
