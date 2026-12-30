/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - title keys that the ppc can use

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/syscalls.h>

#include "content/stream_key.h"
#include "crypto/crypto.h"
#include "launch/active_title.h"
#include "memory.h"
#include "ticket/ticket.h"
#include "title/title_id.h"
#include "tmd/tmd.h"

// a title needs exactly one of these flags to be streamed, the second one is only for WFS
#define TITLE_FLAG_DATA     0x04
#define TITLE_FLAG_WFS      0x20

#define WFS_USER_ID         0x13
#define FIRST_TITLE_USER_ID 0x1000
#define PPC_PROCESS_ID      0xF

static s32 CheckAccess(u32 userId, const TicketView* view, const TitleMetadata* tmd)
{
	const u32 flags = tmd->TitleFlags & (TITLE_FLAG_DATA | TITLE_FLAG_WFS);
	const bool isWfs = userId == WFS_USER_ID;

	if (!IsSameTitle(view->Title, tmd->Title) || (!isWfs && userId < FIRST_TITLE_USER_ID) ||
	    (flags != TITLE_FLAG_DATA && !(isWfs && flags == TITLE_FLAG_WFS)))
		return ES_EINVAL;

	const bool isPermitted = isWfs ? (WFS_USER_ID & ~view->PermittedTitleMask) == view->PermittedTitleId :
	                                 IsActiveTitlePermitted(view->PermittedTitleId, view->PermittedTitleMask);
	return isPermitted ? IPC_SUCCESS : ES_EACCES;
}

s32 CreateStreamKey(u32 userId, const TicketView* view, const void* tmdData, u32 tmdSize, u32* handle)
{
	TitleMetadata* tmd;
	Ticketv0* ticket = NULL;
	u32 key = NO_KEY;

	s32 ret = CopyTmd(tmdData, tmdSize, &tmd);
	if (ret != IPC_SUCCESS)
		return ret;

	ret = CheckAccess(userId, view, tmd);
	// the view comes from the ppc, only the ticket on the nand has a title key
	if (ret == IPC_SUCCESS)
		ret = FindTicketById(view->Title, view->TicketId, &ticket);
	if (ret == IPC_SUCCESS)
		ret = VerifyContainerWithStore(TmdContainer, tmd, tmdSize, true);
	if (ret == IPC_SUCCESS)
		ret = VerifyContainerWithStore(TicketContainer, ticket, sizeof(Ticketv0), true);
	if (ret == IPC_SUCCESS)
		ret = CreateKey(PrivateKey, AES_128, &key);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCSetOwnership(key, 1u << (userId == WFS_USER_ID ? WFS_USER_ID : PPC_PROCESS_ID));
	if (ret == IPC_SUCCESS)
		ret = ImportTitleKey(ticket, key);

	if (ret == IPC_SUCCESS)
		*handle = key;
	else
		DeleteKey(&key);

	FreeBuffer(ticket);
	FreeBuffer(tmd);
	return ret;
}

s32 DeleteStreamKey(u32 handle)
{
	return OSIOSCDeleteObject(handle);
}
