/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - tickets, the right to use a title

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

#define TICKET_VERSION_1 1

// The size of a ticket with its version 1 part, 0 when it is not in the available data
u32 GetTicketSize(const Ticketv0* ticket, u32 availableSize);

// ioctlv 0x01
s32 ImportTicket(const void* data, u32 size, const void* certificates, u32 certificatesSize);
// ioctlv 0x18
s32 DeleteTicket(const TicketView* view);

// These find a version 0 ticket of a title. A title without a ticket can have one for all titles of its type, that has
// 0 as its title id. The ticket has to be freed with FreeBuffer. ES_NO_TICKET when there is none
s32 FindTicketById(TitleID title, u64 ticketId, Ticketv0** ticket);
// the first one with a limit that is not reached
s32 FindUsableTicket(TitleID title, Ticketv0** ticket);

void GenerateTicketView(const Ticketv0* ticket, TicketView* view);
// ioctlv 0x12 and 0x13. When views is NULL they are only counted, otherwise count is the size of views
s32 GetTicketViews(TitleID title, TicketView* views, u32* count);
// Is this really a view of an installed ticket
s32 CheckTicketView(const TicketView* view);

// The ticket of a view, if the active title is allowed to have it.
// ioctlv 0x40
s32 GetV0TicketFromView(const TicketView* view, Ticketv0* output);
// ioctlv 0x43 and 0x44, when output is NULL only the size is returned
s32 GetTicketFromView(const TicketView* view, void* output, u32* size);
