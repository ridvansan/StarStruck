/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	resourceManager - manager to maintain all device resources

	Copyright (C) 2021	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>
#include <ios/errno.h>
#include <ios/processor.h>

#include "core/defines.h"
#include "core/hollywood.h"
#include "crypto/aes.h"
#include "crypto/sha.h"
#include "interrupt/irq.h"
#include "memory/memory.h"
#include "messaging/ipc.h"
#include "messaging/resourceManager.h"
#include "filedesc/filedesc_types.h"

// which device names the ppc can open. A name is allowed when the bit of its hash is set, see GetPpcAccessRights
static u8 hashTable[0x10] = { 0 };
static u32 hashTableSalt = 0;
static u32 hashTableCount = 0;
ResourceManager ResourceManagers[MAX_RESOURCES] SRAM_BSS;

u32 GetPpcAccessRights(const char* resourcePath)
{
	if (hashTableCount == 0)
		return 1;

	u32 salt = hashTableSalt;
	for (; *resourcePath != '\0'; resourcePath++)
		salt = salt ^ (((salt * 128) + (u32)(*resourcePath)) + (salt >> 5));

	return (1 << hashTable[salt % hashTableCount] & salt) != 0 ? 1 : 0;
}

#ifndef MIOS
static u32 ReadBits(const u8* data, u32 position, u32 count)
{
	u32 value = 0;
	for (u32 bit = 0; bit < count; bit++, position++)
		value |= (u32)(data[position / 8] >> (position % 8) & 1) << bit;

	return value;
}

// Limits what the ppc can open. rights are the IPC_RIGHTS_SIZE bytes of the tmd of a disc: 12 bits salt, 4 bits count, then a 5 bit
// table entry for every count, lowest bit first. This can only be done once, except when count is 0 (everything is allowed)
s32 SetIpcAccessRights(const u8* rights)
{
	const u32 interrupts = DisableInterrupts();
	s32 ret = IPC_SUCCESS;

	if (CurrentThread->ProcessId != ESId)
	{
		ret = IPC_EACCES;
		goto returnSetIpcAccessRights;
	}

	if (hashTableCount != 0 || CheckMemoryPointer(rights, IPC_RIGHTS_SIZE, 3, CurrentThread->ProcessId, 0) != 0)
	{
		ret = IPC_EINVAL;
		goto returnSetIpcAccessRights;
	}

	const u32 salt = ReadBits(rights, 0, 12);
	hashTableSalt = ~salt << 16 | salt;
	hashTableCount = ReadBits(rights, 12, 4);
	for (u32 index = 0; index < hashTableCount; index++)
		hashTable[index] = (u8)ReadBits(rights, 16 + index * 5, 5);

	for (u32 index = 0; index < MAX_RESOURCES; index++)
		ResourceManagers[index].PpcHasAccessRights = GetPpcAccessRights(ResourceManagers[index].DevicePath);

	write32(HW_IPC_ARMCTRL, IPC_ARM_IX1 | IPC_ARM_IX2 | IPC_ARM_Y2);

returnSetIpcAccessRights:
	RestoreInterrupts(interrupts);
	return ret;
}
#endif

s32 RegisterResourceManager(const char* devicePath, const s32 queueid)
{
	u32 interrupts = DisableInterrupts();
	s32 ret = 0;
	u32 devicePathLen = strnlen(devicePath, MAX_PATHLEN);
	s32 resourceManagerId;

	if (devicePathLen >= MAX_PATHLEN)
	{
		ret = IPC_EINVAL;
		goto returnRegisterResource;
	}

#ifndef MIOS
	if (CheckMemoryPointer(devicePath, devicePathLen, 3, CurrentThread->ProcessId, CurrentThread->ProcessId) != 0 ||
	    queueid < 0 || queueid >= MAX_MESSAGEQUEUES)
	{
		ret = IPC_EINVAL;
		goto returnRegisterResource;
	}
#endif

	if (MessageQueues[queueid].ProcessId != CurrentThread->ProcessId)
	{
		ret = IPC_EACCES;
		goto returnRegisterResource;
	}

	for (resourceManagerId = 0; resourceManagerId < MAX_DEVICES; resourceManagerId++)
	{
		if (strncmp(devicePath, ResourceManagers[resourceManagerId].DevicePath, MAX_PATHLEN - 1) == 0)
		{
			ret = IPC_EEXIST;
			goto returnRegisterResource;
		}

		if (ResourceManagers[resourceManagerId].DevicePath[0] == '\0')
			break;
	}

	if (resourceManagerId >= MAX_DEVICES)
	{
		ret = IPC_EMAX;
		goto returnRegisterResource;
	}

	memcpy(ResourceManagers[resourceManagerId].DevicePath, devicePath, devicePathLen + 1);
	ResourceManagers[resourceManagerId].PathLength = devicePathLen;
	ResourceManagers[resourceManagerId].Queue = &MessageQueues[queueid];
	ResourceManagers[resourceManagerId].ProcessId = CurrentThread->ProcessId;
	ResourceManagers[resourceManagerId].PpcHasAccessRights = GetPpcAccessRights(devicePath);

#ifndef MIOS
	if (!memcmp(devicePath, AES_DEVICE_NAME, AES_DEVICE_NAME_SIZE))
		AesFileDescriptor.BelongsToResource = &ResourceManagers[resourceManagerId];

	if (!memcmp(devicePath, SHA_DEVICE_NAME, SHA_DEVICE_NAME_SIZE))
		ShaFileDescriptor.BelongsToResource = &ResourceManagers[resourceManagerId];
#endif

returnRegisterResource:
	RestoreInterrupts(interrupts);
	return ret;
}
