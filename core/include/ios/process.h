/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	process - information about the processes (modules) of IOS

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

// used by OSSetProcessPriorities and OSGetProcessPriorities
typedef struct
{
	u32 ProcessId;
	s32 Priority;
} ProcessPriority;
CHECK_SIZE(ProcessPriority, 0x08);
