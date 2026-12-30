/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - names and ranges of title ids

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

static inline bool IsSameTitle(TitleID first, TitleID second)
{
	return first.Type == second.Type && first.Id == second.Id;
}

static inline bool IsSystemMenu(TitleID title)
{
	return title.Type == SystemTitle && title.Id == SystemMenuTitleId;
}

// boot2, the system menu, every IOS, BC and MIOS. These are protected, a console does not start without them
static inline bool IsProtectedTitle(TitleID title)
{
	return title.Type == SystemTitle && title.Id >= Boot2TitleId && title.Id <= MiosTitleId;
}

// everything that runs on starlet: every IOS, BC and MIOS
static inline bool IsKernelTitle(TitleID title)
{
	return title.Type == SystemTitle && title.Id >= FirstIosTitleId && title.Id <= MiosTitleId;
}
