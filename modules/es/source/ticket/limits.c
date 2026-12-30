/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - tickets that can only be used for some time or some launches

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/syscalls.h>
#include <string.h>

#include "filesystem/fs.h"
#include "launch/active_title.h"
#include "launch/launch.h"
#include "memory.h"
#include "ticket/limits.h"

#define CONSUMPTION_FILE   "/sys/cc.sys"
#define MICROSECONDS       1000000u
// the time between the end of the ticket and the end of the title
#define GRACE_TIME_SECONDS 300

typedef enum
{
	Measuring,    // the time that was used is stored every interval
	LastInterval, // the next message of the timer is the end of the ticket
	TimeIsUp,     // the message after this one ends the title
} PlaytimeState;

static s32 TimerId = -1;
static PlaytimeState State;
static u32 IntervalIndex;
static u32 IntervalSeconds;
static u32 ElapsedSeconds;

static TicketLimit* FindLimit(TicketLimit limits[TICKET_LIMIT_COUNT], TicketLimitType type)
{
	for (u32 index = 0; index < TICKET_LIMIT_COUNT; index++)
	{
		if (limits[index].Type == type)
			return &limits[index];
	}

	return NULL;
}

static bool HasLimits(const Ticketv0* ticket)
{
	for (u32 index = 0; index < TICKET_LIMIT_COUNT; index++)
	{
		if (ticket->Limits[index].Type != NoLimit && ticket->Limits[index].Type != DisabledLimit)
			return true;
	}

	return false;
}

// ---- the file with what is used up

static TicketLimitEntry* FindEntry(TicketLimitEntry* entries, u32 count, u64 ticketId)
{
	for (u32 index = 0; index < count; index++)
	{
		if (entries[index].TicketId == ticketId)
			return &entries[index];
	}

	return NULL;
}

// A ticket that was never used has used nothing
static s32 ReadConsumption(u64 ticketId, TicketLimitEntry* consumption, bool* isFound)
{
	TicketLimitEntry* entries;
	u32 size;

	memset(consumption, 0, sizeof(TicketLimitEntry));
	consumption->TicketId = ticketId;
	*isFound = false;

	const s32 ret = ReadWholeFile(CONSUMPTION_FILE, 0, (void**)&entries, &size);
	if (ret != IPC_SUCCESS)
		return ret == FS_ENOENT ? IPC_SUCCESS : ret;

	const TicketLimitEntry* entry = FindEntry(entries, size / sizeof(TicketLimitEntry), ticketId);
	if (entry != NULL)
	{
		*consumption = *entry;
		*isFound = true;
	}

	FreeBuffer(entries);
	return IPC_SUCCESS;
}

static s32 WriteConsumption(const TicketLimitEntry* consumption)
{
	static const char temporaryFile[] = "/tmp/cc.sys";
	TicketLimitEntry* entries;
	u32 size;

	s32 ret = ReadWholeFile(CONSUMPTION_FILE, sizeof(TicketLimitEntry), (void**)&entries, &size);
	if (ret == FS_ENOENT)
	{
		size = 0;
		entries = AllocateBuffer(sizeof(TicketLimitEntry));
		ret = entries == NULL ? ES_ENOMEM : IPC_SUCCESS;
	}
	if (ret != IPC_SUCCESS)
		return ret;

	u32 count = size / sizeof(TicketLimitEntry);
	TicketLimitEntry* entry = FindEntry(entries, count, consumption->TicketId);
	if (entry == NULL)
		entry = &entries[count++];
	*entry = *consumption;

	// with version control an old copy of the nand can not bring back the time that is used up
	DeletePath(temporaryFile);
	ret = CreateFile(temporaryFile, 0, ReadWrite, ReadWrite, NoAccess);
	if (ret == IPC_SUCCESS)
		ret = SetFileVersionControl(temporaryFile, 1);
	if (ret == IPC_SUCCESS)
	{
		const u32 newSize = count * sizeof(TicketLimitEntry);
		const s32 fd = OpenFile(temporaryFile, ReadWrite);
		ret = fd;
		if (fd >= 0)
		{
			const s32 written = WriteFile(fd, entries, newSize);
			ret = OSCloseFD(fd);
			if (written != (s32)newSize)
				ret = IOS_EIO;
		}
	}
	if (ret == IPC_SUCCESS)
		ret = RenamePath(temporaryFile, CONSUMPTION_FILE);

	FreeBuffer(entries);
	return ret;
}

static s32 AddConsumption(u64 ticketId, TicketLimitType type, u32 amount)
{
	TicketLimitEntry consumption;
	bool isFound;

	const s32 ret = ReadConsumption(ticketId, &consumption, &isFound);
	if (ret != IPC_SUCCESS)
		return ret;

	TicketLimit* limit = FindLimit(consumption.Limits, type);
	if (limit == NULL)
		limit = FindLimit(consumption.Limits, NoLimit);
	if (limit == NULL)
		return ES_EINVAL;

	limit->Type = type;
	limit->Value += amount;
	return WriteConsumption(&consumption);
}

s32 GetConsumption(u64 ticketId, TicketLimit* limits, u32* count)
{
	TicketLimitEntry consumption;
	bool isFound;

	const s32 ret = ReadConsumption(ticketId, &consumption, &isFound);
	if (ret != IPC_SUCCESS)
		return ret;

	const u32 limitCount = isFound ? TICKET_LIMIT_COUNT : 0;
	if (limits != NULL)
	{
		if (*count < limitCount)
			return ES_EINVAL;
		memcpy(limits, consumption.Limits, limitCount * sizeof(TicketLimit));
	}

	*count = limitCount;
	return IPC_SUCCESS;
}

// ---- checking the limits

static bool IsMeasured(TicketLimitType type)
{
	return type == PlaytimeLimit || type == LaunchCountLimit;
}

s32 CheckTicketLimits(const Ticketv0* ticket)
{
	TicketLimitEntry consumption;
	bool isFound;

	if (!HasLimits(ticket))
		return IPC_SUCCESS;

	const s32 ret = ReadConsumption(ticket->TicketId, &consumption, &isFound);
	if (ret != IPC_SUCCESS)
		return ret;

	for (u32 index = 0; index < TICKET_LIMIT_COUNT; index++)
	{
		const TicketLimit* limit = &ticket->Limits[index];
		if (!IsMeasured(limit->Type))
			continue;

		const TicketLimit* used = FindLimit(consumption.Limits, limit->Type);
		if ((used == NULL ? 0 : used->Value) >= limit->Value)
			return ES_TICKET_EXPIRED;
	}

	return IPC_SUCCESS;
}

// ---- measuring the time

void SetPlaytimeTimer(s32 timerId)
{
	TimerId = timerId;
}

static void StartTimer(u32 seconds)
{
	IntervalSeconds = seconds;
	OSRestartTimer(TimerId, seconds * MICROSECONDS, seconds * MICROSECONDS);
}

// The longer a title runs the less often the time is stored. IOS can also read behind these tables
static u32 GetInterval(void)
{
	static const u16 intervals[] = { 30, 60, 300 };
	static const u16 startTimes[] = { 0, 60, 600 };

	if (IntervalIndex + 1 < ARRAY_LENGTH(intervals) && ElapsedSeconds == startTimes[IntervalIndex + 1])
		IntervalIndex++;

	return intervals[IntervalIndex];
}

static s32 GetRemainingTime(const Ticketv0* ticket, u32* seconds)
{
	TicketLimitEntry consumption;
	bool isFound;

	const TicketLimit* limit = FindLimit((TicketLimit*)ticket->Limits, PlaytimeLimit);
	*seconds = 0;
	if (limit == NULL)
		return ES_EINVAL;

	const s32 ret = ReadConsumption(ticket->TicketId, &consumption, &isFound);
	if (ret != IPC_SUCCESS)
		return ret;

	const TicketLimit* used = FindLimit(consumption.Limits, PlaytimeLimit);
	const u32 usedSeconds = used == NULL ? 0 : used->Value;
	*seconds = usedSeconds < limit->Value ? limit->Value - usedSeconds : 0;
	return IPC_SUCCESS;
}

static void StartNextInterval(u32 remainingSeconds)
{
	const u32 interval = GetInterval();
	State = remainingSeconds <= interval ? LastInterval : Measuring;
	StartTimer(remainingSeconds <= interval ? remainingSeconds : interval);
}

s32 StartTicketLimits(const Ticketv0* ticket)
{
	u32 seconds;

	if (FindLimit((TicketLimit*)ticket->Limits, LaunchCountLimit) != NULL)
	{
		const s32 ret = AddConsumption(ticket->TicketId, LaunchCountLimit, 1);
		if (ret != IPC_SUCCESS)
			return ret;
	}

	if (FindLimit((TicketLimit*)ticket->Limits, PlaytimeLimit) == NULL)
		return IPC_SUCCESS;

	const s32 ret = GetRemainingTime(ticket, &seconds);
	if (ret != IPC_SUCCESS)
		return ret;

	IntervalIndex = 0;
	ElapsedSeconds = 0;
	StartNextInterval(seconds);
	return IPC_SUCCESS;
}

void UpdatePlaytime(void)
{
	u32 seconds;

	OSStopTimer(TimerId);
	if (ActiveTitle.Ticket == NULL || FindLimit(ActiveTitle.Ticket->Limits, PlaytimeLimit) == NULL)
		return;

	if (State == TimeIsUp)
	{
		LaunchInstalledTitle((TitleID){ SystemTitle, SystemMenuTitleId }, false);
		return;
	}

	// a console that can not store the time does not give it away either
	ElapsedSeconds += IntervalSeconds;
	AddConsumption(ActiveTitle.Ticket->TicketId, PlaytimeLimit, IntervalSeconds);
	if (State == Measuring && GetRemainingTime(ActiveTitle.Ticket, &seconds) == IPC_SUCCESS && seconds != 0)
	{
		StartNextInterval(seconds);
		return;
	}

	State = TimeIsUp;
	StartTimer(GRACE_TIME_SECONDS);
}
