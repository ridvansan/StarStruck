/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - reading the contents of titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "content/content.h"
#include "content/shared_content.h"
#include "filesystem/fs.h"
#include "launch/active_title.h"
#include "memory.h"
#include "paths.h"
#include "ticket/ticket.h"
#include "title/title_id.h"
#include "tmd/tmd.h"

#define MAX_OPEN_CONTENTS 16
#define NOT_OPEN          -1

// every version of the Shop Channel: "HAB" and the region
#define SHOP_CHANNEL_ID   0x484142

typedef struct
{
	s32 FileDescriptor;
	u32 UserId;
} ContentHandle;

static ContentHandle Handles[MAX_OPEN_CONTENTS];

void InitContentHandles(void)
{
	for (u32 index = 0; index < MAX_OPEN_CONTENTS; index++) Handles[index].FileDescriptor = NOT_OPEN;
}

static s32 FindHandle(u32 userId, u32 handle, s32* fileDescriptor)
{
	if (handle >= MAX_OPEN_CONTENTS)
		return ES_EINVAL;

	if (Handles[handle].UserId != userId)
		return ES_EACCES;

	*fileDescriptor = Handles[handle].FileDescriptor;
	return *fileDescriptor == NOT_OPEN ? IPC_EINVAL : IPC_SUCCESS;
}

s32 GetContentPath(const TitleMetadata* tmd, const TitleMetadataContent* content, char path[MAX_FILE_PATH])
{
	char name[SHARED_CONTENT_NAME_LENGTH];

	if ((content->Type & CONTENT_SHARED) == 0)
	{
		snprintf(path, MAX_FILE_PATH, TITLE_CONTENT_PATH, tmd->Title.Type, tmd->Title.Id, content->ContentId);
		return IPC_SUCCESS;
	}

	const s32 ret = FindSharedContent(content->Hash, name, NULL);
	if (ret == IPC_SUCCESS)
		snprintf(path, MAX_FILE_PATH, SHARED_CONTENT_PATH, name);

	return ret;
}

s32 OpenContentFile(const TitleMetadata* tmd, u32 index, u32 userId)
{
	char path[MAX_FILE_PATH];
	u32 handle = 0;

	const TitleMetadataContent* content = FindContentByIndex(tmd, index);
	if (content == NULL)
		return ES_EINVAL;

	while (handle < MAX_OPEN_CONTENTS && Handles[handle].FileDescriptor != NOT_OPEN) handle++;
	if (handle == MAX_OPEN_CONTENTS)
		return FS_EFDEXHAUSTED;

	const s32 ret = GetContentPath(tmd, content, path);
	if (ret != IPC_SUCCESS)
		return ret;

	const s32 fd = OpenFile(path, Read);
	// IOS bug: a shared content that can not be opened still gets a handle, reading it is what fails
	if (fd < 0 && (content->Type & CONTENT_SHARED) == 0)
		return fd;

	Handles[handle] = (ContentHandle){ .FileDescriptor = fd, .UserId = userId };
	return (s32)handle;
}

s32 OpenContent(u32 userId, u32 index)
{
	u32 titleUserId;

	if (ActiveTitle.Tmd == NULL)
		return ES_EINVAL;

	const s32 ret = GetTitleUserId(ActiveTitle.Tmd->Title, &titleUserId);
	if (ret != IPC_SUCCESS)
		return ret;

	if (userId != ES_USER_ID && userId != titleUserId)
		return ES_EACCES;

	return OpenContentFile(ActiveTitle.Tmd, index, userId);
}

// IOS reads the tmd of the active title even when there is no active title. Here nobody has access in that case
static bool CanAccessTitle(u32 userId, const TicketView* view)
{
	u32 systemMenuUserId;

	if (userId == ES_USER_ID)
		return true;

	if (GetTitleUserId((TitleID){ SystemTitle, SystemMenuTitleId }, &systemMenuUserId) == IPC_SUCCESS && userId == systemMenuUserId)
		return true;

	if (ActiveTitle.Tmd != NULL && ActiveTitle.Tmd->Title.Type == SysChannelTitle &&
	    ActiveTitle.Tmd->Title.Id >> 8 == SHOP_CHANNEL_ID)
		return true;

	return IsActiveTitlePermitted(view->PermittedTitleId, view->PermittedTitleMask);
}

s32 OpenTitleContent(u32 userId, TitleID title, const TicketView* view, u32 index)
{
	TitleMetadata* tmd;
	u32 size;

	if (!IsSameTitle(title, view->Title))
		return ES_EINVAL;

	s32 ret = CheckTicketView(view);
	if (ret != IPC_SUCCESS)
		return ret;

	if (!CanAccessTitle(userId, view))
		return ES_EACCES;

	ret = ReadStoredTmd(title, &tmd, &size);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = OpenContentFile(tmd, index, userId);
	FreeBuffer(tmd);
	return ret;
}

s32 ReadContent(u32 userId, u32 handle, void* data, u32 size)
{
	s32 fd;
	const s32 ret = FindHandle(userId, handle, &fd);
	return ret == IPC_SUCCESS ? ReadFile(fd, data, size) : ret;
}

s32 SeekContent(u32 userId, u32 handle, s32 offset, SeekMode mode)
{
	s32 fd;
	const s32 ret = FindHandle(userId, handle, &fd);
	return ret == IPC_SUCCESS ? SeekFile(fd, offset, mode) : ret;
}

s32 CloseContent(u32 userId, u32 handle)
{
	s32 fd;
	const s32 ret = FindHandle(userId, handle, &fd);
	if (ret != IPC_SUCCESS)
		return ret;

	Handles[handle].FileDescriptor = NOT_OPEN;
	return OSCloseFD(fd);
}
