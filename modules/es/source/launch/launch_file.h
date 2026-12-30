/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - telling the next IOS what to do

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// The title that has to be started after the reload
#define LAUNCH_FILE "/sys/launch.sys"
// The disc that is in the drive, with its tmd
#define DISC_FILE   "/sys/disc.sys"

typedef struct
{
	TitleID Title;
	TicketView View;
	TitleMetadata Tmd; // only for a disc
} LaunchInformation;
CHECK_SIZE(LaunchInformation, 0xE0 + sizeof(TitleMetadata));

// Without a tmd only the title and the view are stored
s32 CreateLaunchFile(const char* path, TitleID title, const TicketView* view, const TitleMetadata* tmd);
s32 DeleteLaunchFile(const char* path);
// The information has to be freed with FreeBuffer. The tmd is only there when hasTmd is set
s32 ReadLaunchFile(const char* path, bool hasTmd, LaunchInformation** information);
