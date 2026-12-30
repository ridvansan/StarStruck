/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_nand - /dev/fs and the files of the nand, in memory

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

// Has the same rules as the FS module where ES depends on them: which names can be moved, what an open file blocks,
// the order of a directory and the errors

#define NAND_NO_LIMIT ((u32) - 1)

void NandReset(void);
// Go back to how the nand was before, without the files that were open. There is only one copy
void NandSave(void);
void NandRestore(void);
// Creates the directories too
void NandWriteFile(const char* path, const void* data, u32 size);
void NandCreateDirectory(const char* path);
void NandDelete(const char* path);
// NULL when there is no such file
const void* NandGetFile(const char* path, u32* size);
bool NandExists(const char* path);
void NandCheckAttributes(const char* path, u32 userId, u16 groupId, u8 owner, u8 group, u8 other);
void NandPrint(void);

// Everything fails after this number of changes, like when the power is gone
void NandSetChangeLimit(u32 changes);
u32 NandGetChangeCount(void);
// What FS does when IOS starts: nothing is open and /tmp is empty
void NandRestart(void);
u32 NandGetOpenCount(void);

// the part of the file syscalls that the nand handles
bool NandIsHandle(s32 fd);
s32 NandOpen(const char* path, s32 mode);
s32 NandClose(s32 fd);
s32 NandRead(s32 fd, void* data, u32 size);
s32 NandWrite(s32 fd, const void* data, u32 size);
s32 NandSeek(s32 fd, s32 offset, s32 mode);
s32 NandIoctl(s32 fd, u32 command, void* input, u32 inputLength, void* output, u32 outputLength);
s32 NandReadDirectory(const char* path, char* names, u32* count);
