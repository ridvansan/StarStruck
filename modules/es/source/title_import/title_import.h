/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - installing titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "title_import/title_transfer.h"

// ioctlv 0x02: starts with the tmd. The ticket has to be installed already
s32 StartTitleImport(TitleTransfer* transfer, const void* tmd, u32 tmdSize, const void* certificates, u32 certificatesSize);
// ioctlv 0x2B: the same for a title that was exported by this console, that is encrypted with the backup key
s32 StartTitleReimport(TitleTransfer* transfer, const void* tmd, u32 tmdSize);
// ioctlv 0x06
s32 FinishTitleImport(TitleTransfer* transfer);
// ioctlv 0x2F
s32 CancelTitleImport(TitleTransfer* transfer);

// ioctlv 0x03: returns a handle for the content
s32 StartContentImport(TitleTransfer* transfer, TitleID title, u32 contentId);
// ioctlv 0x04: the next part of the encrypted content, it can have any size
s32 ImportContentData(TitleTransfer* transfer, s32 handle, const void* data, u32 size);
// ioctlv 0x05: ES_HASH_MISMATCH when it is not the content that the tmd asks for
s32 FinishContentImport(TitleTransfer* transfer, s32 handle);
// Forgets about the content that is being imported, if there is one
void CloseContentImport(TitleTransfer* transfer);
