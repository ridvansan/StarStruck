/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ticket_test - tickets and their views

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <fs/errors.h>
#include <string.h>

#include "es/es_client.h"
#include "es/es_tests.h"
#include "es/mock_nand.h"
#include "runtime/test.h"

#define CHANNEL_TICKETS    "/ticket/00010001/54455354.tik"
#define CHANNEL_TICKETS_V1 "/ticket/00010001/54455354.tv1"

static void TestImportTicket(void)
{
	static u8 data[0x400] ALIGNED(0x40);
	static const u16 offsets[] = { 0x04, 0x140, 0x1BF, 0x1D0, 0x1DF, 0x1EB, 0x222, 0x2A3 };
	const TestData ticket = { data, Channel.Ticket.Size };

	StartTestConsole();
	const s32 handle = EsOpen(0);
	const u32 changeCount = NandGetChangeCount();
	for (u32 index = 0; index < ARRAY_LENGTH(offsets); index++)
	{
		memcpy(data, Channel.Ticket.Data, Channel.Ticket.Size);
		data[offsets[index]] ^= 1;
		CHECK(ImportTestTicket(handle, ticket) != IPC_SUCCESS);
	}

	memcpy(data, Channel.Ticket.Data, Channel.Ticket.Size);
	CHECK_EQUAL(ImportTestTicket(handle, (TestData){ data, 0 }), ES_EINVAL);
	CHECK_EQUAL(ImportTestTicket(handle, (TestData){ data, ticket.Size - 4 }), ES_EINVAL);
	CHECK_EQUAL(ImportTestTicket(handle, (TestData){ data, ticket.Size + 4 }), ES_EINVAL);
	CHECK_EQUAL(ImportTestTicket(handle, (TestData){ Version1Ticket.Data, Version1Ticket.Size - 4 }), ES_EINVAL);
	CHECK_EQUAL(ImportTestTicket(handle, (TestData){ Version1Ticket.Data, sizeof(Ticketv0) }), ES_EINVAL);
	CHECK_EQUAL(ImportTestTicket(handle, TicketOfCp), ES_EINVAL);
	// the certificates of something else
	CHECK_EQUAL(ES_CALL(handle, EsImportTicket, 3, 0, BUFFER(data, ticket.Size),
	                    BUFFER(CpCertificate.Data, CpCertificate.Size), BUFFER(NULL, 0)),
	            ES_UNKNOWN_ISSUER);
	CHECK_EQUAL(NandGetChangeCount(), changeCount);

	// the same ticket again changes nothing, and it does not matter where the data is
	memcpy(data + 1, Channel.Ticket.Data, Channel.Ticket.Size);
	CHECK_EQUAL(ImportTestTicket(handle, (TestData){ data + 1, ticket.Size }), IPC_SUCCESS);
	CheckTestFile(CHANNEL_TICKETS, Channel.Ticket);
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestConsoleTicket(void)
{
	static u8 data[sizeof(Ticketv0)] ALIGNED(0x40);
	const Ticketv0* ticket = (const Ticketv0*)data;
	u32 size;

	StartTestConsole();
	const s32 handle = EsOpen(0);
	const TicketView view = MakeTestView(Channel.Ticket);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTicket, 1, 0, VALUE(view)), IPC_SUCCESS);
	CHECK_EQUAL(InstallTestTitle(handle, &NewChannel), ES_NO_TICKET);

	memcpy(data, ConsoleTicket.Data, sizeof(data));
	data[offsetof(Ticketv0, DeviceId) + 3] ^= 1;
	CHECK_EQUAL(ImportTestTicket(handle, (TestData){ data, sizeof(data) }), ES_DEVICE_ID_MISMATCH);

	// on the nand it has the same title key as the ticket that is for every console
	CHECK_EQUAL(ImportTestTicket(handle, ConsoleTicket), IPC_SUCCESS);
	const void* stored = NandGetFile(CHANNEL_TICKETS, &size);
	CHECK_EQUAL(size, sizeof(Ticketv0));
	memcpy(data, stored, sizeof(data));
	CHECK_BYTES(ticket->TitleKey, ((const Ticketv0*)Channel.Ticket.Data)->TitleKey, sizeof(ticket->TitleKey));
	CHECK_EQUAL(ticket->DeviceId, 0x12AB34CD);
	CHECK_EQUAL(InstallTestTitle(handle, &NewChannel), IPC_SUCCESS);
	CheckInstalled(&NewChannel);
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestTicketViews(void)
{
	TicketView views[3], expected;
	u32 count = 0, size = 0;

	StartTestConsole();
	const s32 handle = EsOpen(0);
	CHECK_EQUAL(ImportTestTicket(handle, SecondChannelTicket), IPC_SUCCESS);
	CHECK_EQUAL(ImportTestTicket(handle, Version1Ticket), IPC_SUCCESS);
	CHECK_EQUAL(GetTestFileSize(CHANNEL_TICKETS), 2 * sizeof(Ticketv0));
	CheckTestFile(CHANNEL_TICKETS_V1, Version1Ticket);

	CHECK_EQUAL(GetTestTitleValue(handle, EsGetTicketViewCount, Channel.Title, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 2);
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketViews, 2, 1, VALUE(Channel.Title), VALUE(count),
	                    BUFFER(views, 2 * sizeof(TicketView))),
	            IPC_SUCCESS);
	expected = MakeTestView(Channel.Ticket);
	CHECK_BYTES(&views[0], &expected, sizeof(TicketView));
	expected = MakeTestView(SecondChannelTicket);
	CHECK_BYTES(&views[1], &expected, sizeof(TicketView));
	CHECK_EQUAL(views[1].Limits[0].Value, 60);
	count = 1;
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketViews, 2, 1, VALUE(Channel.Title), VALUE(count),
	                    BUFFER(views, sizeof(TicketView))),
	            ES_EINVAL);
	CHECK_EQUAL(GetTestTitleValue(handle, EsGetTicketViewCount, Data.Title, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 0);

	// a ticket that the ppc has
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketView, 1, 1, BUFFER(Channel.Ticket.Data, sizeof(Ticketv0)), VALUE(views[2])),
	            IPC_SUCCESS);
	CHECK_BYTES(&views[2], &views[0], sizeof(TicketView));
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketView, 1, 1, BUFFER(NULL, 0), VALUE(views[2])), ES_EINVAL);

	// the version 1 ticket is only there when the others are gone
	views[0].TicketId++;
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTicket, 1, 0, VALUE(views[0])), ES_NO_TICKET);
	views[0].TicketId--;
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTicket, 1, 0, VALUE(views[0])), IPC_SUCCESS);
	CheckTestFile(CHANNEL_TICKETS, SecondChannelTicket);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTicket, 1, 0, VALUE(expected)), IPC_SUCCESS);
	CHECK(!NandExists(CHANNEL_TICKETS));
	CHECK_EQUAL(GetTestTitleValue(handle, EsGetTicketViewCount, Channel.Title, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 1);
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketViews, 2, 1, VALUE(Channel.Title), VALUE(count),
	                    BUFFER(views, sizeof(TicketView))),
	            IPC_SUCCESS);
	expected = MakeTestView(Version1Ticket);
	CHECK_BYTES(&views[0], &expected, sizeof(TicketView));
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketFromViewSize, 1, 1, VALUE(expected), VALUE(size)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTicket, 1, 0, VALUE(expected)), IPC_SUCCESS);
	CHECK(!NandExists("/ticket/00010001") && NandExists("/ticket/00000001"));
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTicket, 1, 0, VALUE(expected)), FS_ENOENT);

	// nobody can start the console without these
	expected = MakeTestView(SystemMenu.Ticket);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTicket, 1, 0, VALUE(expected)), ES_EINVAL);
	EsCheckResources(0, 0, 0);
	EsStop();
}

void TestTickets(void)
{
	TestImportTicket();
	TestConsoleTicket();
	TestTicketViews();
}
