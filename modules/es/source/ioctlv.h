/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the commands of /dev/es

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/ipc.h>

#include "title_import/title_transfer.h"

// Someone who has /dev/es open
typedef struct
{
	TitleTransfer Transfer;
	u32 UserId;
	bool IsOpen;
} ESContext;

// Checks the vectors of a command and executes it. Everything that is wrong with the vectors is ES_EINVAL
s32 HandleIoctlv(ESContext* context, const IoctlvMessage* message);
