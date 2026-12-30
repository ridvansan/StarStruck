/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - what ES does when IOS starts

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/printk.h>
#include <ios/syscalls.h>

#include "content/content.h"
#include "filesystem/fs.h"
#include "launch/launch.h"
#include "launch/launch_file.h"
#include "launch/startup.h"
#include "memory.h"
#include "title_import/import_files.h"
#include "tmd/tmd.h"

#define WFS_USER_ID    0x13
#define META_GROUP_ID  1
#define FINAL_PRIORITY 0x50

typedef struct
{
	const char* Path;
	u8 OwnerPermissions;
	u8 GroupPermissions;
	u8 OtherPermissions;
} StartupDirectory;

static const StartupDirectory Directories[] = {
	{ "/sys", ReadWrite, ReadWrite, NoAccess },      { "/ticket", ReadWrite, ReadWrite, NoAccess },
	{ "/title", ReadWrite, ReadWrite, Read },        { "/shared1", ReadWrite, ReadWrite, NoAccess },
	{ "/shared2", ReadWrite, ReadWrite, ReadWrite }, { "/tmp", ReadWrite, ReadWrite, ReadWrite },
	{ "/import", ReadWrite, ReadWrite, NoAccess },   { "/meta", ReadWrite, ReadWrite, ReadWrite },
	{ "/wfs", ReadWrite, NoAccess, NoAccess },
};

// Nothing was started and no disc was in the drive when this IOS started
static bool IsWaitingForDisc = false;

static s32 CreateStartupDirectories(void)
{
	SFFSStatistics stats ALIGNED(0x20);
	u32 userId;

	// IOS formats a nand without a filesystem. That can also be a nand that this FS can not read, and it deletes everything
	s32 ret = GetNandStatistics(&stats);
	if (ret != IPC_SUCCESS)
		return ret;

	for (u32 index = 0; index < ARRAY_LENGTH(Directories); index++)
	{
		const StartupDirectory* directory = &Directories[index];
		ret = CreateDirectory(directory->Path, 0, directory->OwnerPermissions, directory->GroupPermissions,
		                      directory->OtherPermissions);
		if (ret != IPC_SUCCESS && ret != FS_EEXIST)
			return ret;
	}

	ret = GetTitleUserId((TitleID){ SystemTitle, SystemMenuTitleId }, &userId);
	if (ret == IPC_SUCCESS)
		ret = SetAttributes("/meta", userId, META_GROUP_ID, 0, ReadWrite, ReadWrite, ReadWrite);
	if (ret == IPC_SUCCESS)
		ret = SetAttributes("/wfs", WFS_USER_ID, WFS_USER_ID, 0, ReadWrite, NoAccess, NoAccess);

	return ret;
}

// The first content of an IOS has the kernel and the modules that are needed to read the nand, the others are one module each
static s32 LaunchOtherModules(void)
{
	const TitleID ios = { SystemTitle, (OSGetIosVersion() >> 16) & 0xFF };
	char path[MAX_FILE_PATH];
	TitleMetadata* tmd;
	u32 size;

	s32 ret = ReadStoredTmd(ios, &tmd, &size);
	if (ret != IPC_SUCCESS)
		return ret;

	for (u32 index = 0; ret == IPC_SUCCESS && index < tmd->ContentCount; index++)
	{
		if (tmd->Contents[index].Index == tmd->BootIndex)
			continue;

		ret = GetContentPath(tmd, &tmd->Contents[index], path);
		if (ret == IPC_SUCCESS)
			ret = OSLaunchModule(path);
	}

	FreeBuffer(tmd);
	return ret < 0 ? ret : IPC_SUCCESS;
}

static s32 LaunchTitleOfFile(void)
{
	LaunchInformation* information;
	TitleMetadata* tmd = NULL;
	u32 size;

	s32 ret = ReadLaunchFile(LAUNCH_FILE, false, &information);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = ReadStoredTmd(information->Title, &tmd, &size);
	if (ret == IPC_SUCCESS)
		ret = OSSetIpcAccessRights(tmd->IpcMask);
	if (ret == IPC_SUCCESS)
		ret = LaunchTitle(information->Title, &information->View, false);

	// a title that does not start should not be tried again by the next IOS
	if (ret != IPC_SUCCESS)
	{
		printk("ES: unable to start title %08x-%08x: %d\n", information->Title.Type, information->Title.Id, ret);
		DeleteLaunchFile(LAUNCH_FILE);
	}

	FreeBuffer(tmd);
	FreeBuffer(information);
	return IPC_SUCCESS;
}

static s32 ApplyRightsOfDiscFile(void)
{
	LaunchInformation* information;

	s32 ret = ReadLaunchFile(DISC_FILE, true, &information);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = OSSetIpcAccessRights(information->Tmd.IpcMask);
	DeleteLaunchFile(DISC_FILE);
	FreeBuffer(information);
	return ret;
}

void StartSystem(void)
{
	static const u8 noRights[sizeof(((TitleMetadata*)NULL)->IpcMask)] = { 0 };

	s32 ret = CreateStartupDirectories();
	if (ret != IPC_SUCCESS)
	{
		printk("ES: unable to prepare the nand: %d\n", ret);
		return;
	}

	FinishStaleImports();
	ret = LaunchOtherModules();
	if (ret != IPC_SUCCESS)
		printk("ES: unable to start the other modules: %d\n", ret);
	OSSetThreadPriority(0, FINAL_PRIORITY);

	ret = LaunchTitleOfFile();
	if (ret == FS_ENOENT)
		ret = ApplyRightsOfDiscFile();
	if (ret == FS_ENOENT)
	{
		ret = OSSetIpcAccessRights(noRights);
		IsWaitingForDisc = true;
	}

	if (ret != IPC_SUCCESS)
		printk("ES: unable to start: %d\n", ret);
}

s32 GiveRightsToFirstDisc(const TitleMetadata* tmd, bool* wasFirst)
{
	*wasFirst = IsWaitingForDisc;
	if (!IsWaitingForDisc)
		return IPC_SUCCESS;

	IsWaitingForDisc = false;
	return OSSetIpcAccessRights(tmd->IpcMask);
}
