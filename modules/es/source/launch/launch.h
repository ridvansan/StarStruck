/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - starting titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// Starts a title with one of its tickets. A title of the ppc runs with the IOS it asks for, so that one is started first.
// After that ES starts again and finds a file that tells it to start the title
// ioctlv 0x08
s32 LaunchTitle(TitleID title, const TicketView* view, bool keepPpcStopped);
// The same, with the first ticket of the title
s32 LaunchInstalledTitle(TitleID title, bool keepPpcStopped);

// ioctlv 0x25: starts the GameCube mode
s32 LaunchBc(void);
