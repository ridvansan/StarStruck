/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	es_client - the commands of ES, as a program on the ppc uses them

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <fs/types.h>
#include <ios/errno.h>
#include <ios/processor.h>
#include <string.h>

#include "es/es_client.h"
#include "es/mock_nand.h"
#include "paths.h"
#include "runtime/test.h"

u8 TestBuffer[TEST_BUFFER_SIZE] ALIGNED(0x40);

s32 ImportTestTicket(s32 handle, TestData ticket)
{
	return ES_CALL(handle, EsImportTicket, 3, 0, BUFFER(ticket.Data, ticket.Size),
	               BUFFER(Certificates.Data, Certificates.Size), BUFFER(NULL, 0));
}

s32 StartTestImport(s32 handle, const TestTitle* title)
{
	const u32 isLastDvd = 1;
	return ES_CALL(handle, EsStartTitleImport, 4, 0, BUFFER(title->Tmd.Data, title->Tmd.Size),
	               BUFFER(Certificates.Data, Certificates.Size), BUFFER(NULL, 0), VALUE(isLastDvd));
}

s32 ImportTestContent(s32 handle, const TestTitle* title, const TestContent* content, u32 pieceSize)
{
	const s32 contentHandle = ES_CALL(handle, EsStartContentImport, 2, 0, VALUE(title->Title), VALUE(content->Id));
	if (contentHandle < 0)
		return contentHandle;

	for (u32 offset = 0; offset < content->Encrypted.Size; offset += pieceSize)
	{
		const u32 remainingSize = content->Encrypted.Size - offset;
		// the data of the ppc has to be aligned to 4 bytes
		memcpy(TestBuffer, content->Encrypted.Data + offset, remainingSize < pieceSize ? remainingSize : pieceSize);
		const s32 ret = ES_CALL(handle, EsImportContentData, 2, 0, VALUE(contentHandle),
		                        BUFFER(TestBuffer, remainingSize < pieceSize ? remainingSize : pieceSize));
		if (ret != IPC_SUCCESS)
			return ret;
	}

	return ES_CALL(handle, EsFinishContentImport, 1, 0, VALUE(contentHandle));
}

s32 InstallTestTitle(s32 handle, const TestTitle* title)
{
	s32 ret = StartTestImport(handle, title);
	for (u32 index = 0; ret == IPC_SUCCESS && index < title->ContentCount; index++)
		ret = ImportTestContent(handle, title, &title->Contents[index], TEST_BUFFER_SIZE);

	return ret == IPC_SUCCESS ? ES_CALL_EMPTY(handle, EsFinishTitleImport) : ret;
}

s32 InstallWithTicket(s32 handle, const TestTitle* title)
{
	const s32 ret = ImportTestTicket(handle, title->Ticket);
	return ret == IPC_SUCCESS ? InstallTestTitle(handle, title) : ret;
}

void StartTestConsole(void)
{
	static bool isInstalled = false;

	if (!isInstalled)
	{
		EsReset();
		EsStart();
		const s32 handle = EsOpen(0);
		CHECK_EQUAL(InstallWithTicket(handle, &Ios), IPC_SUCCESS);
		CHECK_EQUAL(InstallWithTicket(handle, &SystemMenu), IPC_SUCCESS);
		CHECK_EQUAL(InstallWithTicket(handle, &Channel), IPC_SUCCESS);
		CHECK_EQUAL(EsClose(handle), IPC_SUCCESS);
		EsCheckResources(0, 0, 0);
		EsStop();
		NandSave();
		isInstalled = true;
	}

	EsReset();
	NandRestore();
	EsStart();
}

s32 GetTestValue(s32 handle, EsCommand command, u32* value)
{
	return ES_CALL(handle, command, 0, 1, VALUE(*value));
}

s32 GetTestTitleValue(s32 handle, EsCommand command, TitleID title, u32* value)
{
	return ES_CALL(handle, command, 1, 1, VALUE(title), VALUE(*value));
}

u32 GetTestFileSize(const char* path)
{
	u32 size;
	return NandGetFile(path, &size) == NULL ? (u32)-1 : size;
}

void CheckTestFile(const char* path, TestData expected)
{
	u32 size;
	const void* data = NandGetFile(path, &size);

	if (data == NULL)
		TestPrint("%s does not exist\n", path);
	CHECK(data != NULL);
	CHECK_EQUAL(size, expected.Size);
	if (size == expected.Size)
		CHECK_BYTES(data, expected.Data, size);
}

void CheckInstalled(const TestTitle* title)
{
	const TitleMetadata* tmd = (const TitleMetadata*)title->Tmd.Data;
	char path[MAX_FILE_PATH];
	u32 count = 0, fileCount = 1;

	snprintf(path, sizeof(path), TITLE_TMD_PATH, title->Title.Type, title->Title.Id);
	CheckTestFile(path, title->Tmd);
	for (u32 index = 0; index < title->ContentCount; index++)
	{
		if ((tmd->Contents[index].Type & CONTENT_SHARED) != 0)
			continue;

		snprintf(path, sizeof(path), TITLE_CONTENT_PATH, title->Title.Type, title->Title.Id,
		         title->Contents[index].Id);
		CheckTestFile(path, title->Contents[index].Plain);
		fileCount++;
	}

	snprintf(path, sizeof(path), TITLE_CONTENT_DIRECTORY, title->Title.Type, title->Title.Id);
	CHECK_EQUAL(NandReadDirectory(path, NULL, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, fileCount);
	CHECK_EQUAL(NandReadDirectory("/tmp", NULL, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 0);
	snprintf(path, sizeof(path), IMPORT_DIRECTORY, title->Title.Type, title->Title.Id);
	CHECK(!NandExists(path));
}

TicketView MakeTestView(TestData data)
{
	const Ticketv0* ticket = (const Ticketv0*)data.Data;
	TicketView view = { .Version = ticket->Version };

	// everything from the id on is the same
	memcpy(&view.TicketId, &ticket->TicketId, sizeof(TicketView) - offsetof(TicketView, TicketId));
	view.CommonKeyIndex = 0;
	return view;
}
