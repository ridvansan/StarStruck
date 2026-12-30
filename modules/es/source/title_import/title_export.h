/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - exporting titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "title_import/title_transfer.h"

// ioctlv 0x26: the output gets the tmd and has to have its size
s32 StartTitleExport(TitleTransfer* transfer, TitleID title, void* output, u32 size);
// ioctlv 0x2A
s32 FinishTitleExport(TitleTransfer* transfer);

// ioctlv 0x27: returns a handle for the content
s32 StartContentExport(TitleTransfer* transfer, TitleID title, u32 contentId);
// ioctlv 0x28: the next part of the content, encrypted with the backup key
s32 ExportContentData(TitleTransfer* transfer, u32 handle, void* data, u32 size);
// ioctlv 0x29
s32 FinishContentExport(TitleTransfer* transfer, u32 handle);
