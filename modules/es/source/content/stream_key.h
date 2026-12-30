/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - title keys that the ppc can use

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// ioctlv 0x3C: gives a user the title key of a title, to decrypt data that the title streams.
// The key itself stays in the kernel, the user only gets the handle
s32 CreateStreamKey(u32 userId, const TicketView* view, const void* tmd, u32 tmdSize, u32* handle);
// ioctlv 0x3D: for any key, the kernel checks nothing but that ES is an owner
s32 DeleteStreamKey(u32 handle);
