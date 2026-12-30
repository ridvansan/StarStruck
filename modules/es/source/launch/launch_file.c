/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - telling the next IOS what to do

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <string.h>

#include "filesystem/fs.h"
#include "launch/launch_file.h"
#include "memory.h"
#include "tmd/tmd.h"

// This file is as big as the biggest launch file and only there to keep that much of the nand free
#define PLACEHOLDER_FILE "/sys/space.sys"

static s32 WriteSystemFile(const char* path, const void* data, u32 size)
{
	return CreateAndWriteFile(path, 0, ReadWrite, ReadWrite, NoAccess, data, size);
}

s32 CreateLaunchFile(const char* path, TitleID title, const TicketView* view, const TitleMetadata* tmd)
{
	const u32 tmdSize = tmd == NULL ? 0 : GetTmdSize(tmd);
	const u32 size = (u32)offsetof(LaunchInformation, Tmd) + tmdSize;

	LaunchInformation* information = AllocateBuffer(size);
	if (information == NULL)
		return ES_ENOMEM;

	information->Title = title;
	information->View = *view;
	if (tmd != NULL)
		memcpy(&information->Tmd, tmd, tmdSize);

	DeletePath(PLACEHOLDER_FILE);
	const s32 ret = WriteSystemFile(path, information, size);
	FreeBuffer(information);
	return ret;
}

s32 DeleteLaunchFile(const char* path)
{
	const s32 ret = DeletePath(path);
	if (ret != IPC_SUCCESS)
		return ret;

	void* placeholder = AllocateBuffer(sizeof(LaunchInformation));
	if (placeholder == NULL)
		return ES_ENOMEM;

	memset(placeholder, 0, sizeof(LaunchInformation));
	const s32 writeRet = WriteSystemFile(PLACEHOLDER_FILE, placeholder, sizeof(LaunchInformation));
	FreeBuffer(placeholder);
	return writeRet;
}

s32 ReadLaunchFile(const char* path, bool hasTmd, LaunchInformation** information)
{
	const u32 tmdOffset = offsetof(LaunchInformation, Tmd);
	u32 size;

	const s32 ret = ReadWholeFile(path, 0, (void**)information, &size);
	if (ret != IPC_SUCCESS)
		return ret;

	if (size >= tmdOffset && (!hasTmd || IsTmd(&(*information)->Tmd, size - tmdOffset)))
		return IPC_SUCCESS;

	FreeBuffer(*information);
	*information = NULL;
	return IOS_SHORT_READ;
}
