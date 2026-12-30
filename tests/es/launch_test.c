/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	launch_test - starting titles and discs, and what they are allowed to do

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
#include "launch/launch_file.h"
#include "runtime/test.h"

#define IOS_KERNEL   "/title/00000001/0000003a/content/00000000.app"
#define DATA_TICKETS "/ticket/00010004/44415441.tik"
#define CHANNEL_USER 0x1002

s32 LaunchTestTitle(s32 handle, const TestTitle* title)
{
	const TicketView view = MakeTestView(title->Ticket);
	return ES_CALL(handle, EsLaunchTitle, 2, 0, VALUE(title->Title), VALUE(view));
}

void RunTestTitle(const TestTitle* title)
{
	const s32 handle = EsOpen(0);
	CHECK_EQUAL(LaunchTestTitle(handle, title), IPC_SUCCESS);
	EsStop();
	EsStart();
	CHECK(Kernel.BinaryPath[0] != '\0');
}

static void TestStartup(void)
{
	static const u8 noRights[12] = { 0 };

	EsReset();
	EsStart();
	NandCheckAttributes("/sys", 0, 0, 3, 3, 0);
	NandCheckAttributes("/title", 0, 0, 3, 3, 1);
	NandCheckAttributes("/tmp", 0, 0, 3, 3, 3);
	NandCheckAttributes("/meta", SYSTEM_MENU_USER, 1, 3, 3, 3);
	NandCheckAttributes("/wfs", 0x13, 0x13, 3, 0, 0);
	EsCheckResources(0, 0, 0);
	EsStop();

	StartTestConsole();
	CHECK_EQUAL(Kernel.ModuleCount, 3);
	CHECK_EQUAL(strcmp(Kernel.ModulePaths[0], "/title/00000001/0000003a/content/00000001.app"), 0);
	CHECK_EQUAL(strcmp(Kernel.ModulePaths[1], "/shared1/00000000.app"), 0);
	CHECK_EQUAL(strcmp(Kernel.ModulePaths[2], "/title/00000001/0000003a/content/00000003.app"), 0);
	CHECK_EQUAL(Kernel.IpcRightsCount, 1);
	CHECK_BYTES(Kernel.IpcRights, noRights, sizeof(noRights));
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestLaunch(void)
{
	TitleID title;

	StartTestConsole();
	Kernel.HasDi = true;
	s32 handle = EsOpen(0);
	CHECK_EQUAL(ES_CALL(handle, EsGetTitleId, 0, 1, VALUE(title)), ES_EINVAL);

	// first the IOS of the title starts, this does not return on a console
	CHECK_EQUAL(LaunchTestTitle(handle, &Channel), IPC_SUCCESS);
	CHECK_EQUAL(strcmp(Kernel.KernelPath, IOS_KERNEL), 0);
	CHECK_EQUAL(Kernel.KernelVersion, 0x3A1820);
	CHECK(Kernel.IsPpcStopped && Kernel.BinaryPath[0] == '\0');
	CHECK_EQUAL(GetTestFileSize(LAUNCH_FILE), 0xE0);
	EsStop();

	// then that one starts the title
	EsStart();
	CHECK_EQUAL(strcmp(Kernel.BinaryPath, "/title/00010001/54455354/content/00000000.app"), 0);
	CHECK_BYTES(Kernel.IpcRights, Channel.Tmd.Data + offsetof(TitleMetadata, IpcMask), sizeof(Kernel.IpcRights));
	CHECK_EQUAL(Kernel.PpcUserId, CHANNEL_USER);
	CHECK_EQUAL(Kernel.PpcGroupId, 0x3031);
	CHECK(Kernel.HasPpcAhbAccess);
	CHECK(Kernel.DiCommand[0] == 0x8E000000 && Kernel.DiCommand[1] == 1);
	CHECK(!Kernel.IsTimerRunning);
	CHECK(!NandExists(LAUNCH_FILE));
	CHECK_EQUAL(GetTestFileSize("/sys/space.sys"), sizeof(LaunchInformation));
	EsCheckResources(0, 0, 0);

	handle = EsOpen(CHANNEL_USER);
	CHECK_EQUAL(ES_CALL(handle, EsGetTitleId, 0, 1, VALUE(title)), IPC_SUCCESS);
	CHECK_BYTES(&title, &Channel.Title, sizeof(title));
	EsStop();

	// the file is only good for one time
	Kernel.BinaryPath[0] = '\0';
	EsStart();
	CHECK(Kernel.BinaryPath[0] == '\0');
	EsStop();
}

static void TestLaunchFailure(void)
{
	TicketView view = MakeTestView(Channel.Ticket);

	StartTestConsole();
	s32 handle = EsOpen(0);
	view.TicketId++;
	CHECK_EQUAL(ES_CALL(handle, EsLaunchTitle, 2, 0, VALUE(Channel.Title), VALUE(view)), ES_NO_TICKET);
	CHECK_EQUAL(LaunchTestTitle(handle, &Data), ES_NO_TICKET);
	Kernel.LaunchResult = IPC_EINVAL;
	CHECK_EQUAL(LaunchTestTitle(handle, &Channel), IPC_EINVAL);
	CHECK(!NandExists(LAUNCH_FILE));
	EsCheckResources(0, 0, 0);

	// the title disappears before the new IOS starts
	Kernel.LaunchResult = IPC_SUCCESS;
	CHECK_EQUAL(LaunchTestTitle(handle, &Channel), IPC_SUCCESS);
	EsStop();
	NandDelete("/title/00010001/54455354/content/00000000.app");
	EsStart();
	CHECK(!NandExists(LAUNCH_FILE) && Kernel.BinaryPath[0] == '\0');
	EsCheckResources(0, 0, 0);

	handle = EsOpen(0);
	CHECK_EQUAL(LaunchTestTitle(handle, &Channel), FS_ENOENT);
	EsStop();
}

static void TestLaunchKernels(void)
{
	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(LaunchTestTitle(handle, &Ios), IPC_SUCCESS);
	CHECK(!Kernel.IsPpcStopped && !NandExists(LAUNCH_FILE));
	CHECK_EQUAL(Kernel.KernelVersion, 0x3A1820);
	EsStop();

	EsStart();
	handle = EsOpen(0);
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsLaunchBc), ES_NO_TICKET);
	CHECK_EQUAL(InstallWithTicket(handle, &Bc), IPC_SUCCESS);
	Kernel.CoreClock = 162;
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsLaunchBc), ES_EINVAL);
	Kernel.CoreClock = 243;
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsLaunchBc), IPC_SUCCESS);
	CHECK_EQUAL(strcmp(Kernel.KernelPath, "/title/00000001/00000100/content/00000000.app"), 0);
	CHECK_EQUAL(Kernel.KernelVersion, 6);
	EsStop();
}

static void TestSetUser(void)
{
	StartTestConsole();
	const s32 systemMenu = EsOpen(SYSTEM_MENU_USER), other = EsOpen(CHANNEL_USER);
	CHECK_EQUAL(ES_CALL(other, EsSetUser, 1, 0, VALUE(Channel.Title)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(systemMenu, EsSetUser, 1, 0, VALUE(Data.Title)), FS_ENOENT);
	CHECK_EQUAL(ES_CALL(systemMenu, EsSetUser, 1, 0, VALUE(Channel.Title)), IPC_SUCCESS);
	CHECK(Kernel.PpcUserId == CHANNEL_USER && Kernel.PpcGroupId == 0x3031);
	EsStop();
}

static u32 GetUsed(s32 handle, TicketLimitType type)
{
	const TicketView view = MakeTestView(Demo.Ticket);
	TicketLimit limits[TICKET_LIMIT_COUNT];
	u32 count = 0;

	CHECK_EQUAL(ES_CALL(handle, EsGetConsumption, 1, 2, VALUE(view.TicketId), BUFFER(NULL, 0), VALUE(count)), IPC_SUCCESS);
	if (count == 0)
		return 0;

	CHECK_EQUAL(count, TICKET_LIMIT_COUNT);
	CHECK_EQUAL(ES_CALL(handle, EsGetConsumption, 1, 2, VALUE(view.TicketId), VALUE(limits), VALUE(count)), IPC_SUCCESS);
	for (u32 index = 0; index < count; index++)
	{
		if (limits[index].Type == type)
			return limits[index].Value;
	}

	return 0;
}

static void TestLimits(void)
{
	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(InstallWithTicket(handle, &Demo), IPC_SUCCESS);
	CHECK_EQUAL(GetUsed(handle, LaunchCountLimit), 0);
	RunTestTitle(&Demo);

	handle = EsOpen(0);
	CHECK_EQUAL(GetUsed(handle, LaunchCountLimit), 1);
	CHECK(Kernel.IsTimerRunning);
	CHECK_EQUAL(Kernel.TimerSeconds, 30);
	EsSendTimer();
	CHECK_EQUAL(GetUsed(handle, PlaytimeLimit), 30);
	CHECK_EQUAL(Kernel.TimerSeconds, 30);
	EsSendTimer();
	CHECK_EQUAL(GetUsed(handle, PlaytimeLimit), 60);
	CHECK_EQUAL(Kernel.TimerSeconds, 30);
	EsStop();

	// the time goes on where it was, and the last launch is used up
	EsStart();
	RunTestTitle(&Demo);
	handle = EsOpen(0);
	CHECK_EQUAL(GetUsed(handle, LaunchCountLimit), 2);
	CHECK_EQUAL(Kernel.TimerSeconds, 30);
	Kernel.KernelPath[0] = '\0';
	EsSendTimer();
	CHECK_EQUAL(GetUsed(handle, PlaytimeLimit), 90);
	CHECK_EQUAL(Kernel.TimerSeconds, 300);
	EsSendTimer();
	CHECK_EQUAL(strcmp(Kernel.KernelPath, IOS_KERNEL), 0);
	EsStop();
	EsStart();
	CHECK_EQUAL(strcmp(Kernel.BinaryPath, "/title/00000001/00000002/content/00000010.app"), 0);
	CHECK_EQUAL(Kernel.PpcUserId, SYSTEM_MENU_USER);

	handle = EsOpen(0);
	CHECK_EQUAL(LaunchTestTitle(handle, &Demo), ES_TICKET_EXPIRED);
	CHECK_EQUAL(InstallTestTitle(handle, &Demo), ES_TICKET_EXPIRED);
	EsStop();
}

// The time also ends when it can not be stored
static void TestLimitsOfFullNand(void)
{
	StartTestConsole();
	const s32 handle = EsOpen(0);
	CHECK_EQUAL(InstallWithTicket(handle, &Demo), IPC_SUCCESS);
	RunTestTitle(&Demo);
	EsSendTimer();
	EsSendTimer();
	NandSetChangeLimit(0);
	CHECK_EQUAL(Kernel.TimerSeconds, 30);
	EsSendTimer();
	CHECK_EQUAL(Kernel.TimerSeconds, 300);
	EsStop();
}

// A ticket of another title that is made for the running title
static void TestTicketOfOtherTitle(void)
{
	static u8 output[sizeof(Ticketv0)] ALIGNED(0x40);
	const TicketView view = MakeTestView(Data.Ticket), channelView = MakeTestView(Channel.Ticket);
	u32 size = 0;

	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(ImportTestTicket(handle, Data.Ticket), IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL(handle, EsGetV0TicketFromView, 1, 1, VALUE(view), VALUE(output)), ES_EINVAL);
	RunTestTitle(&Channel);

	handle = EsOpen(CHANNEL_USER);
	CHECK_EQUAL(ES_CALL(handle, EsGetV0TicketFromView, 1, 1, VALUE(view), VALUE(output)), IPC_SUCCESS);
	CHECK_BYTES(output, Data.Ticket.Data, sizeof(output));
	CHECK_EQUAL(ES_CALL(handle, EsGetV0TicketFromView, 1, 1, VALUE(channelView), VALUE(output)), ES_EACCES);
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketFromViewSize, 1, 1, VALUE(view), VALUE(size)), IPC_SUCCESS);
	CHECK_EQUAL(size, sizeof(Ticketv0));
	size -= 4;
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketFromView, 2, 1, VALUE(view), VALUE(size), BUFFER(output, size)), ES_EINVAL);
	size += 4;
	memset(output, 0, sizeof(output));
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketFromView, 2, 1, VALUE(view), VALUE(size), VALUE(output)), IPC_SUCCESS);
	CHECK_BYTES(output, Data.Ticket.Data, sizeof(output));

	// the ticket on the nand decides, not the title that asks
	Ticketv0* ticket = (Ticketv0*)output;
	memcpy(output, Data.Ticket.Data, sizeof(output));
	ticket->CanExport = 1;
	NandWriteFile(DATA_TICKETS, output, sizeof(output));
	CHECK_EQUAL(ES_CALL(handle, EsGetV0TicketFromView, 1, 1, VALUE(view), VALUE(output)), ES_EACCES);
	memcpy(output, Data.Ticket.Data, sizeof(output));
	ticket->PermittedTitleId++;
	NandWriteFile(DATA_TICKETS, output, sizeof(output));
	CHECK_EQUAL(ES_CALL(handle, EsGetV0TicketFromView, 1, 1, VALUE(view), VALUE(output)), ES_EACCES);
	EsStop();
}

static void TestActiveTmd(void)
{
	static u8 output[0x400] ALIGNED(0x40);
	u32 size = 0;
	TicketView view;

	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(GetTestValue(handle, EsGetActiveTmdSize, &size), ES_EINVAL);
	RunTestTitle(&Channel);
	handle = EsOpen(CHANNEL_USER);
	CHECK_EQUAL(GetTestValue(handle, EsGetActiveTmdSize, &size), IPC_SUCCESS);
	CHECK_EQUAL(size, Channel.Tmd.Size);
	CHECK_EQUAL(ES_CALL(handle, EsGetActiveTmd, 1, 1, VALUE(size), BUFFER(output, size)), IPC_SUCCESS);
	CHECK_BYTES(output, Channel.Tmd.Data, size);
	CHECK_EQUAL(ES_CALL(handle, EsGetTmdViewSize, 1, 1, BUFFER(NULL, 0), VALUE(size)), IPC_SUCCESS);
	CHECK_EQUAL(size, 0x5C + Channel.ContentCount * 0x10);
	CHECK_EQUAL(ES_CALL(handle, EsGetTicketView, 1, 1, BUFFER(NULL, 0), VALUE(view)), IPC_SUCCESS);
	const TicketView expected = MakeTestView(Channel.Ticket);
	CHECK_BYTES(&view, &expected, sizeof(view));
	EsStop();
}

s32 VerifyTestDisc(s32 handle, const TestTitle* disc, u32* key, FinalShaHash* hashes)
{
	return ES_CALL(handle, EsVerifyDisc, 4, 2, BUFFER(Certificates.Data, Certificates.Size), BUFFER(NULL, 0),
	               BUFFER(disc->Ticket.Data, disc->Ticket.Size), BUFFER(disc->Tmd.Data, disc->Tmd.Size),
	               VALUE(*key), BUFFER(hashes, disc->ContentCount * sizeof(FinalShaHash)));
}

static void TestDisc(void)
{
	static u8 data[0x20] ALIGNED(0x40);
	const TitleMetadata* tmd = (const TitleMetadata*)Disc.Tmd.Data;
	const u8* rights = Disc.Tmd.Data + offsetof(TitleMetadata, IpcMask);
	const TicketView view = MakeTestView(Disc.Ticket);
	FinalShaHash hashes[2] = { 0 };
	u32 key = 0;

	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(VerifyTestDisc(handle, &Disc, &key, hashes), ES_EINVAL);
	const s32 di = EsOpen(DI_USER);
	static u8 ticket[sizeof(Ticketv0)] ALIGNED(0x40);
	memcpy(ticket, Disc.Ticket.Data, sizeof(ticket));
	ticket[0x10] ^= 1;
	TestTitle brokenDisc = Disc;
	brokenDisc.Ticket.Data = ticket;
	CHECK(VerifyTestDisc(di, &brokenDisc, &key, hashes) < 0);
	TestTitle wrongDisc = Disc;
	wrongDisc.Ticket = Channel.Ticket;
	CHECK_EQUAL(VerifyTestDisc(di, &wrongDisc, &key, hashes), ES_EINVAL);
	EsCheckResources(0, 0, 0);

	// no other title was started, so the first disc gets its rights now
	CHECK_EQUAL(VerifyTestDisc(di, &Disc, &key, hashes), IPC_SUCCESS);
	EsCheckResources(0, 0, 1);
	CHECK_BYTES(hashes[0], tmd->Contents[0].Hash, sizeof(FinalShaHash));
	CHECK_BYTES(hashes[1], tmd->Contents[1].Hash, sizeof(FinalShaHash));
	CHECK_BYTES(Kernel.IpcRights, rights, sizeof(Kernel.IpcRights));
	CHECK(Kernel.HasPpcAhbAccess && !NandExists(DISC_FILE));
	CheckTestFile("/title/00010000/52414243/content/title.tmd", Disc.Tmd);
	CHECK_EQUAL(Kernel.PpcUserId, 0x1003);

	// only DI can use the key
	AESBlock iv = { 0 }, unusedIv;
	CHECK_EQUAL(ES_CALL(handle, EsDecrypt, 3, 2, VALUE(key), VALUE(unusedIv),
	                    BUFFER(Disc.Contents[0].Encrypted.Data, 0x20), VALUE(iv), VALUE(data)),
	            ES_EINVAL);
	CHECK_EQUAL(ES_CALL(di, EsDecrypt, 3, 2, VALUE(key), VALUE(unusedIv),
	                    BUFFER(Disc.Contents[0].Encrypted.Data, 0x20), VALUE(iv), VALUE(data)),
	            IPC_SUCCESS);
	CHECK_BYTES(data, Disc.Contents[0].Plain.Data, sizeof(data));
	CHECK_EQUAL(ES_CALL(di, EsDeleteStreamKey, 1, 0, VALUE(key)), IPC_SUCCESS);

	// the next one is for the IOS that starts next
	CHECK_EQUAL(VerifyTestDisc(di, &Disc, &key, hashes), IPC_SUCCESS);
	CHECK_EQUAL(GetTestFileSize(DISC_FILE), 0xE0 + Disc.Tmd.Size);
	CHECK_EQUAL(ES_CALL(di, EsDeleteStreamKey, 1, 0, VALUE(key)), IPC_SUCCESS);
	EsStop();
	memset(Kernel.IpcRights, 0, sizeof(Kernel.IpcRights));
	EsStart();
	CHECK_BYTES(Kernel.IpcRights, rights, sizeof(Kernel.IpcRights));
	CHECK(!NandExists(DISC_FILE));

	// with a ticket that is on the nand
	handle = EsOpen(DI_USER);
	CHECK_EQUAL(ES_CALL(handle, EsVerifyDiscWithView, 4, 2, BUFFER(Certificates.Data, Certificates.Size),
	                    BUFFER(NULL, 0), VALUE(view), BUFFER(Disc.Tmd.Data, Disc.Tmd.Size), VALUE(key), VALUE(hashes)),
	            ES_NO_TICKET);
	CHECK_EQUAL(ImportTestTicket(handle, Disc.Ticket), IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL(handle, EsVerifyDiscWithView, 4, 2, BUFFER(Certificates.Data, Certificates.Size),
	                    BUFFER(NULL, 0), VALUE(view), BUFFER(Disc.Tmd.Data, Disc.Tmd.Size), VALUE(key), VALUE(hashes)),
	            IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteStreamKey, 1, 0, VALUE(key)), IPC_SUCCESS);
	EsStop();
	EsCheckResources(0, 0, 0);
}

void TestLaunching(void)
{
	TestStartup();
	TestLaunch();
	TestLaunchFailure();
	TestLaunchKernels();
	TestSetUser();
	TestLimits();
	TestLimitsOfFullNand();
	TestTicketOfOtherTitle();
	TestActiveTmd();
	TestDisc();
}
