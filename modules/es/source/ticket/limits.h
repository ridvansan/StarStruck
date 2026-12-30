/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - tickets that can only be used for some time or some launches

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// ES_TICKET_EXPIRED when a limit of the ticket is reached
s32 CheckTicketLimits(const Ticketv0* ticket);

// ioctlv 0x16: how much of a ticket is used up. When limits is NULL they are only counted
s32 GetConsumption(u64 ticketId, TicketLimit* limits, u32* count);

// The timer that sends the message for UpdatePlaytime to the queue of ES
void SetPlaytimeTimer(s32 timerId);
// Counts the launch of a title and starts to measure the time when the ticket needs that
s32 StartTicketLimits(const Ticketv0* ticket);
// Has to be called for every message of the timer. A title without time left gets some more to save, then the system menu starts
void UpdatePlaytime(void);
