/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - checking the title of a disc

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/sha.h>

#include "es_types.h"

// the user of the DI module, these commands are only for DI
#define DI_USER_ID 3

// What DI wants to know about a disc
typedef struct
{
	u32 KeyHandle;        // the title key, DI is allowed to use it
	FinalShaHash* Hashes; // of every content
} DiscInformation;

// ioctlv 0x1C: checks the ticket and the tmd of a disc, and makes its title the active one
s32 VerifyDisc(const Ticketv0* ticket, const void* tmd, u32 tmdSize, const void* certificates,
               u32 certificatesSize, DiscInformation* information);
// ioctlv 0x3B: the same for a title that has a ticket on the nand
s32 VerifyDiscWithView(const TicketView* view, const void* tmd, u32 tmdSize, const void* certificates,
                       u32 certificatesSize, DiscInformation* information);
