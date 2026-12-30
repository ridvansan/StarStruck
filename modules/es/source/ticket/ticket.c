/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - tickets, the right to use a title

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "crypto/crypto.h"
#include "filesystem/fs.h"
#include "launch/active_title.h"
#include "memory.h"
#include "paths.h"
#include "ticket/limits.h"
#include "ticket/ticket.h"
#include "title/title.h"
#include "title/title_id.h"

// what a ticket needs to be given to a title. Nobody knows what the 5 stands for
#define EXPORT_MASK    0x0F
#define EXPORT_ALLOWED 0x05

// all tickets of a file, one after the other
typedef struct
{
	u8* Data;
	u32 Size;
} TicketFile;

u32 GetTicketSize(const Ticketv0* ticket, u32 availableSize)
{
	if (availableSize < sizeof(Ticketv0))
		return 0;

	if (ticket->Version == 0)
		return sizeof(Ticketv0);

	const u32 extraSize = availableSize < sizeof(Ticket) ? 0 : ((const Ticket*)ticket)->TicketSize;
	return extraSize == 0 || extraSize > availableSize - sizeof(Ticketv0) ? 0 : sizeof(Ticketv0) + extraSize;
}

// ---- the files with tickets

static void GetTicketPath(TitleID title, u8 version, char path[MAX_FILE_PATH])
{
	if (version == 0)
		snprintf(path, MAX_FILE_PATH, TICKET_PATH, title.Type, title.Id);
	else
		snprintf(path, MAX_FILE_PATH, TICKET_V1_PATH, title.Type, title.Id);
}

static s32 ReadTickets(TitleID title, u8 version, TicketFile* file)
{
	char path[MAX_FILE_PATH];
	GetTicketPath(title, version, path);
	return ReadWholeFile(path, 0, (void**)&file->Data, &file->Size);
}

static s32 WriteTickets(TitleID title, u8 version, const void* data, u32 size)
{
	char path[MAX_FILE_PATH];
	GetTicketPath(title, version, path);
	return CreateAndWriteFile(path, 0, ReadWrite, ReadWrite, NoAccess, data, size);
}

// The ticket at the offset, that moves to the next one. NULL behind the last ticket
static const Ticketv0* GetNextTicket(const TicketFile* file, u32* offset)
{
	const Ticketv0* ticket = (const Ticketv0*)(file->Data + *offset);
	const u32 size = GetTicketSize(ticket, file->Size - *offset);

	*offset += size;
	return size == 0 ? NULL : ticket;
}

static const Ticketv0* FindTicketInFile(const TicketFile* file, u64 ticketId)
{
	u32 offset = 0;
	const Ticketv0* ticket = GetNextTicket(file, &offset);
	while (ticket != NULL && ticket->TicketId != ticketId) ticket = GetNextTicket(file, &offset);

	return ticket;
}

// Writes the file with something else in the place of one ticket. Without an old ticket it is added at the end
static s32 ReplaceTicket(TitleID title, u8 version, const TicketFile* file, const Ticketv0* oldTicket,
                         const void* newTicket, u32 newSize)
{
	const u32 offset = oldTicket == NULL ? file->Size : (u32)((const u8*)oldTicket - file->Data);
	const u32 nextOffset = oldTicket == NULL ? offset : offset + GetTicketSize(oldTicket, file->Size - offset);
	const u32 size = offset + newSize + file->Size - nextOffset;

	u8* data = AllocateBuffer(size + 1);
	if (data == NULL)
		return ES_ENOMEM;

	memcpy(data, file->Data, offset);
	memcpy(data + offset, newTicket, newSize);
	memcpy(data + offset + newSize, file->Data + nextOffset, file->Size - nextOffset);
	const s32 ret = WriteTickets(title, version, data, size);
	FreeBuffer(data);
	return ret;
}

// ---- import and delete

// The title key of a ticket that was bought for one console can only be decrypted by that console.
// Everything else has to be left alone, the signature is made for the ticket with the normal title key
static s32 DepersonalizeTicket(Ticketv0* ticket)
{
	u32 deviceId = 0, serverHandle = NO_KEY, sharedHandle = NO_KEY;
	EngineBlock iv = { 0 }, titleKey = { 0 };

	s32 ret = OSGetIOSCData(KEYRING_CONST_NG_ID, &deviceId);
	if (ret != IPC_SUCCESS)
		return ret;

	if (deviceId != ticket->DeviceId)
		return ES_DEVICE_ID_MISMATCH;

	memcpy(iv.Block, &ticket->TicketId, sizeof(ticket->TicketId));
	memcpy(titleKey.Block, ticket->TitleKey, sizeof(ticket->TitleKey));
	ret = CreateKey(PublicKey, ECC_233, &serverHandle);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCImportPublicKey(ticket->ServerPublicKey, NULL, serverHandle);
	if (ret == IPC_SUCCESS)
		ret = CreateKey(PrivateKey, AES_128, &sharedHandle);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCComputeSharedKey(KEYRING_CONST_NG_PRIVATE_KEY, serverHandle, sharedHandle);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCDecrypt(sharedHandle, iv.Block, titleKey.Block, sizeof(titleKey.Block), titleKey.Block);
	if (ret == IPC_SUCCESS)
		memcpy(ticket->TitleKey, titleKey.Block, sizeof(ticket->TitleKey));

	DeleteKey(&sharedHandle);
	DeleteKey(&serverHandle);
	return ret;
}

// A title can have more than one ticket, only the system titles can not
static s32 StoreTicket(const Ticketv0* ticket, u32 size)
{
	TicketFile file;

	s32 ret = FS_ENOENT;
	if (!IsProtectedTitle(ticket->Title) || ticket->Title.Id == Boot2TitleId)
		ret = ReadTickets(ticket->Title, ticket->Version, &file);
	if (ret == FS_ENOENT)
		return WriteTickets(ticket->Title, ticket->Version, ticket, size);
	if (ret != IPC_SUCCESS)
		return ret;

	const Ticketv0* oldTicket = FindTicketInFile(&file, ticket->TicketId);
	ret = ReplaceTicket(ticket->Title, ticket->Version, &file, oldTicket, ticket, size);
	FreeBuffer(file.Data);
	return ret;
}

s32 ImportTicket(const void* data, u32 size, const void* certificates, u32 certificatesSize)
{
	// the ppc can still change its memory while the ticket is checked, so use a copy
	Ticketv0* ticket = AllocateBuffer(size + 1);
	if (ticket == NULL)
		return ES_ENOMEM;

	memcpy(ticket, data, size);
	s32 ret = size != 0 && GetTicketSize(ticket, size) == size ? IPC_SUCCESS : ES_EINVAL;
	if (ret == IPC_SUCCESS && ticket->DeviceId != 0)
		ret = DepersonalizeTicket(ticket);
	if (ret == IPC_SUCCESS)
		ret = VerifyContainer(TicketContainer, ticket, size, certificates, certificatesSize, true, NO_KEY);
	if (ret == IPC_SUCCESS)
		ret = StoreTicket(ticket, size);

	FreeBuffer(ticket);
	return ret;
}

s32 DeleteTicket(const TicketView* view)
{
	char path[MAX_FILE_PATH];
	TicketFile file;

	if (!CanDeleteTitle(view->Title))
		return ES_EINVAL;

	s32 ret = ReadTickets(view->Title, view->Version, &file);
	if (ret != IPC_SUCCESS)
		return ret;

	const Ticketv0* ticket = FindTicketInFile(&file, view->TicketId);
	if (ticket == NULL)
		ret = ES_NO_TICKET;
	else if (GetTicketSize(ticket, file.Size) != file.Size)
		ret = ReplaceTicket(view->Title, view->Version, &file, ticket, NULL, 0);
	else
	{
		// it was the last one
		GetTicketPath(view->Title, view->Version, path);
		ret = DeletePath(path);
		*strrchr(path, '/') = '\0';
		if (ret == IPC_SUCCESS)
			ret = DeleteDirectoryIfEmpty(path);
	}

	FreeBuffer(file.Data);
	return ret;
}

// ---- finding tickets

static bool IsTicketFor(const Ticketv0* ticket, TitleID title)
{
	return IsSameTitle(ticket->Title, title) || (title.Id & ~ticket->PermittedTitleMask) == ticket->PermittedTitleId;
}

// The first ticket with this id, or the first one that can be used when there is no id
static s32 FindTicketOfFile(TitleID title, TitleID fileTitle, const u64* ticketId, Ticketv0** result)
{
	TicketFile file;
	u32 offset = 0;

	s32 ret = ReadTickets(fileTitle, 0, &file);
	if (ret != IPC_SUCCESS)
		return ret == FS_ENOENT ? ES_NO_TICKET : ret;

	ret = ES_NO_TICKET;
	for (const Ticketv0* ticket = GetNextTicket(&file, &offset); ticket != NULL; ticket = GetNextTicket(&file, &offset))
	{
		if (!IsTicketFor(ticket, title) || (ticketId != NULL && ticket->TicketId != *ticketId))
			continue;

		ret = ticketId != NULL ? IPC_SUCCESS : CheckTicketLimits(ticket);
		if (ret != IPC_SUCCESS)
			continue;

		*result = AllocateBuffer(sizeof(Ticketv0));
		if (*result != NULL)
			memcpy(*result, ticket, sizeof(Ticketv0));
		else
			ret = ES_ENOMEM;
		break;
	}

	FreeBuffer(file.Data);
	return ret;
}

static s32 FindTicket(TitleID title, const u64* ticketId, Ticketv0** ticket)
{
	const TitleID allTitles = { title.Type, 0 };

	*ticket = NULL;
	const s32 ret = FindTicketOfFile(title, title, ticketId, ticket);
	if (ret == IPC_SUCCESS)
		return ret;

	return FindTicketOfFile(title, allTitles, ticketId, ticket) == IPC_SUCCESS ? IPC_SUCCESS : ret;
}

s32 FindTicketById(TitleID title, u64 ticketId, Ticketv0** ticket)
{
	return FindTicket(title, &ticketId, ticket);
}

s32 FindUsableTicket(TitleID title, Ticketv0** ticket)
{
	return FindTicket(title, NULL, ticket);
}

// ---- views

void GenerateTicketView(const Ticketv0* ticket, TicketView* view)
{
	memset(view, 0, sizeof(TicketView));
	view->Version = ticket->Version;
	view->TicketId = ticket->TicketId;
	view->DeviceId = ticket->DeviceId;
	view->Title = ticket->Title;
	view->AccessMask = ticket->AccessMask;
	view->TitleVersion = ticket->TitleVersion;
	view->PermittedTitleId = ticket->PermittedTitleId;
	view->PermittedTitleMask = ticket->PermittedTitleMask;
	view->CanExport = ticket->CanExport;
	// IOS forgets the index of the common key. It has to stay like that, views are compared with each other
	memcpy(view->Unknown, ticket->Unknown, sizeof(view->Unknown));
	memcpy(view->ContentAccess, ticket->ContentAccess, sizeof(view->ContentAccess));
	memcpy(view->Limits, ticket->Limits, sizeof(view->Limits));
}

// Adds the views of a file to the ones that are already there
static s32 AddTicketViews(TitleID title, TitleID fileTitle, u8 version, TicketView* views, u32 maxCount, u32* count)
{
	TicketFile file;
	u32 offset = 0;

	s32 ret = ReadTickets(fileTitle, version, &file);
	if (ret != IPC_SUCCESS)
		return ret == FS_ENOENT ? IPC_SUCCESS : ret;

	for (const Ticketv0* ticket = GetNextTicket(&file, &offset); ticket != NULL; ticket = GetNextTicket(&file, &offset))
	{
		if (!IsTicketFor(ticket, title))
			continue;

		if (views != NULL && *count == maxCount)
		{
			ret = ES_EINVAL;
			break;
		}

		if (views != NULL)
			GenerateTicketView(ticket, &views[*count]);
		(*count)++;
	}

	FreeBuffer(file.Data);
	return ret;
}

s32 GetTicketViews(TitleID title, TicketView* views, u32* count)
{
	const TitleID allTitles = { title.Type, 0 };
	const u32 maxCount = *count;
	u32 viewCount = 0;
	s32 ret = IPC_SUCCESS;

	// the version 1 tickets are only for titles that have nothing else
	for (u8 version = 0; ret == IPC_SUCCESS && viewCount == 0 && version <= TICKET_VERSION_1; version++)
	{
		ret = AddTicketViews(title, title, version, views, maxCount, &viewCount);
		if (ret == IPC_SUCCESS && title.Id != 0)
			ret = AddTicketViews(title, allTitles, version, views, maxCount, &viewCount);
	}

	if (ret == IPC_SUCCESS)
		*count = viewCount;

	return ret;
}

s32 CheckTicketView(const TicketView* view)
{
	u32 count = 0;
	s32 ret = GetTicketViews(view->Title, NULL, &count);
	if (ret != IPC_SUCCESS)
		return ret;

	TicketView* views = AllocateBuffer(count * sizeof(TicketView) + 1);
	if (views == NULL)
		return ES_ENOMEM;

	ret = GetTicketViews(view->Title, views, &count);
	if (ret == IPC_SUCCESS)
	{
		ret = ES_NO_TICKET;
		for (u32 index = 0; index < count && ret != IPC_SUCCESS; index++)
		{
			if (memcmp(&views[index], view, sizeof(TicketView)) == 0)
				ret = IPC_SUCCESS;
		}
	}

	FreeBuffer(views);
	return ret;
}

static s32 GetPermittedTicket(const TicketView* view, u8 version, void* output, u32* size)
{
	TicketFile file;

	s32 ret = ReadTickets(view->Title, version, &file);
	if (ret != IPC_SUCCESS)
		return ret == FS_ENOENT ? ES_NO_TICKET : ret;

	const Ticketv0* ticket = FindTicketInFile(&file, view->TicketId);
	if (ticket == NULL)
		ret = ES_NO_TICKET;
	else if (ActiveTitle.Tmd == NULL)
		ret = ES_EINVAL;
	else if (!IsActiveTitlePermitted(ticket->PermittedTitleId, ticket->PermittedTitleMask) ||
	         (ticket->CanExport & EXPORT_MASK) != EXPORT_ALLOWED)
		ret = ES_EACCES;
	else
	{
		const u32 ticketSize = GetTicketSize(ticket, file.Size - (u32)((const u8*)ticket - file.Data));
		if (output == NULL)
			*size = ticketSize;
		else if (*size < ticketSize)
			ret = ES_EINVAL;
		else
			memcpy(output, ticket, ticketSize);
	}

	FreeBuffer(file.Data);
	return ret;
}

s32 GetV0TicketFromView(const TicketView* view, Ticketv0* output)
{
	u32 size = sizeof(Ticketv0);
	return GetPermittedTicket(view, 0, output, &size);
}

s32 GetTicketFromView(const TicketView* view, void* output, u32* size)
{
	// the size is always the same, IOS does not even check if there is a ticket
	if (view->Version == 0 && output == NULL)
	{
		*size = sizeof(Ticketv0);
		return IPC_SUCCESS;
	}

	return GetPermittedTicket(view, view->Version, output, size);
}
