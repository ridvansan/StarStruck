/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - which versions of a title can be used

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// Can this title be installed on top of what is there now
s32 CheckTitleVersions(const TitleMetadata* tmd);
// ES_BOOT2_TOO_OLD when an IOS, BC or MIOS needs a newer boot2
s32 CheckBoot2Version(const TitleMetadata* tmd);
