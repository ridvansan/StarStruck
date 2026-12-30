/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the title that the ppc runs

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// both or none of these are set
typedef struct
{
	Ticketv0* Ticket;
	TitleMetadata* Tmd;
} ActiveTitleContext;

extern ActiveTitleContext ActiveTitle;

// Takes over the ticket and the tmd, both have to be from AllocateBuffer
void SetActiveTitle(Ticketv0* ticket, TitleMetadata* tmd);
void ResetActiveTitle(void);

// Can the active title use something that is only for some titles, like a ticket of another title
bool IsActiveTitlePermitted(u32 permittedTitleId, u32 permittedTitleMask);

// Gives the ppc the rights to the hardware that the active title asks for. DI only has to know it when a title is launched
s32 ApplyActiveTitleRights(bool notifyDi);
// Gives the files and the devices of the ppc to the user and the group of a title
s32 SetPpcUser(TitleID title, u16 groupId);
