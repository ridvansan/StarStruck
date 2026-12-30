/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the title that the ppc runs

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/syscalls.h>
#include <string.h>

#include "filesystem/fs.h"
#include "launch/active_title.h"
#include "memory.h"

#define PPC_PROCESS_ID         15
#define DI_IOCTL_ENABLE_DVD    0x8E

#define ACCESS_RIGHT_AHB       0x01
#define ACCESS_RIGHT_DVD_VIDEO 0x02

ActiveTitleContext ActiveTitle;

void SetActiveTitle(Ticketv0* ticket, TitleMetadata* tmd)
{
	ResetActiveTitle();
	ActiveTitle = (ActiveTitleContext){ .Ticket = ticket, .Tmd = tmd };
}

void ResetActiveTitle(void)
{
	FreeBuffer(ActiveTitle.Ticket);
	FreeBuffer(ActiveTitle.Tmd);
	memset(&ActiveTitle, 0, sizeof(ActiveTitle));
}

// IOS does not check if there is a tmd, that would read from address 0
bool IsActiveTitlePermitted(u32 permittedTitleId, u32 permittedTitleMask)
{
	return ActiveTitle.Tmd != NULL && ActiveTitle.Tmd->Title.Id != 0 &&
	       (ActiveTitle.Tmd->Title.Id & ~permittedTitleMask) == permittedTitleId;
}

// The first byte of a command of DI is its number, the parameters start at the second word
static void EnableDvdVideo(bool enable)
{
	u32 command[8] ALIGNED(0x20) = { (u32)DI_IOCTL_ENABLE_DVD << 24, enable };

	const s32 fd = OSOpenFD("/dev/di", 0);
	if (fd < 0)
		return;

	// only discs with video need this, so a DI module that does not know it does not stop the title
	OSIoctlFD(fd, DI_IOCTL_ENABLE_DVD, command, sizeof(command), NULL, 0);
	OSCloseFD(fd);
}

s32 ApplyActiveTitleRights(bool notifyDi)
{
	const TitleMetadata* tmd = ActiveTitle.Tmd;
	if (tmd == NULL)
		return ES_EINVAL;

	const s32 ret = OSSetAhbProtection((tmd->AccessRights & ACCESS_RIGHT_AHB) != 0);
	if (ret == IPC_SUCCESS && notifyDi)
		EnableDvdVideo((tmd->AccessRights & ACCESS_RIGHT_DVD_VIDEO) != 0);

	return ret;
}

s32 SetPpcUser(TitleID title, u16 groupId)
{
	u32 userId;

	s32 ret = GetTitleUserId(title, &userId);
	if (ret == IPC_SUCCESS)
		ret = OSSetUID(PPC_PROCESS_ID, userId);
	if (ret == IPC_SUCCESS)
		ret = OSSetGID(PPC_PROCESS_ID, groupId);

	return ret;
}
