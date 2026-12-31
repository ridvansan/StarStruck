/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	debuglog - shared MEM2 ring buffer so PowerPC (ppcloader) can display Starlet logs on TV

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

// Located in MEM2 right below MEM1_MEM2INITHIGH (0x135E0000), accessible to both Starlet and PPC
#define STARSTRUCK_LOG_PHYS  0x135D0000U
#define STARSTRUCK_LOG_MAGIC 0x53544C47U // "STLG"
#define STARSTRUCK_LOG_SIZE  0x4000U
#define STARSTRUCK_LOG_CAP   (STARSTRUCK_LOG_SIZE - 16U)

typedef struct
{
	vu32 Magic;
	vu32 WritePos;
	vu32 ReadPos;
	vu32 TotalBytes;
	char Data[STARSTRUCK_LOG_CAP];
} StarStruckLogBuffer;
CHECK_SIZE(StarStruckLogBuffer, STARSTRUCK_LOG_SIZE);
