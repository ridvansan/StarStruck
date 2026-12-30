/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	title_test - installing, exporting and deleting titles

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
#include "runtime/software_engines.h"
#include "runtime/test.h"

#define CHANNEL_CONTENT "/title/00010001/54455354/content"

static const u8 ExportKey[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };

static bool IsOnNand(const TestTitle* title)
{
	return GetTestFileSize("/title/00010001/54455354/content/title.tmd") == title->Tmd.Size;
}

static void CheckEmptyDirectory(const char* path)
{
	u32 count = 1;
	CHECK_EQUAL(NandReadDirectory(path, NULL, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 0);
}

static void TestInstall(void)
{
	static const u8 firstUsers[] = { 0, 0,  0, 1, 0,    0, 0, 2, 0, 0, 0x10, 0,   0,   0,   0, 1, 0,    0,
		                             0, 58, 0, 0, 0x10, 1, 0, 1, 0, 1, 'T',  'E', 'S', 'T', 0, 0, 0x10, 2 };

	StartTestConsole();
	CheckInstalled(&Ios);
	CheckInstalled(&SystemMenu);
	CheckInstalled(&Channel);
	CheckEmptyDirectory("/import");
	CheckTestFile("/ticket/00010001/54455354.tik", Channel.Ticket);
	CheckTestFile("/shared1/00000000.app", Ios.Contents[2].Plain);
	CheckTestFile("/shared1/00000001.app", Channel.Contents[1].Plain);
	CHECK_EQUAL(GetTestFileSize("/shared1/content.map"), 2 * sizeof(SharedContentEntry));
	CheckTestFile("/sys/uid.sys", (TestData){ firstUsers, sizeof(firstUsers) });
	CHECK_EQUAL(GetTestFileSize("/sys/cert.sys"), CaCertificate.Size + XsCertificate.Size + CpCertificate.Size);

	NandCheckAttributes("/title/00010001/54455354", 0, 0, 3, 3, 1);
	NandCheckAttributes("/title/00010001/54455354/data", 0x1002, 0x3031, 3, 0, 0);
	NandCheckAttributes(CHANNEL_CONTENT, 0, 0, 3, 3, 0);
	NandCheckAttributes("/title/00000001/00000002/data", 0x1000, 1, 3, 0, 0);
	NandCheckAttributes("/ticket/00010001/54455354.tik", 0, 0, 3, 3, 0);
	NandCheckAttributes("/shared1/content.map", 0, 0, 3, 3, 0);
	NandCheckAttributes("/sys/cert.sys", 0, 0, 3, 3, 1);
	EsStop();
}

// The data can come in pieces of any size
static void TestPieces(void)
{
	static const u32 pieceSizes[] = { 1, 0x10, 0x3F, 0x40, 0x123, 0x4000, 0x4001 };

	StartTestConsole();
	const s32 handle = EsOpen(0);
	for (u32 size = 0; size < ARRAY_LENGTH(pieceSizes); size++)
	{
		CHECK_EQUAL(StartTestImport(handle, &Channel), IPC_SUCCESS);
		for (u32 index = 0; index < Channel.ContentCount; index++)
		{
			// everything one byte at a time takes a while
			if (pieceSizes[size] != 1 || index != 1)
				CHECK_EQUAL(ImportTestContent(handle, &Channel, &Channel.Contents[index], pieceSizes[size]), IPC_SUCCESS);
		}
		CHECK_EQUAL(ES_CALL_EMPTY(handle, EsFinishTitleImport), IPC_SUCCESS);
		CheckInstalled(&Channel);
	}

	// what is behind the end of a content is ignored
	TestContent content = Channel.Contents[0];
	static u8 data[0x100] ALIGNED(0x40);
	memcpy(data, content.Encrypted.Data, content.Encrypted.Size);
	content.Encrypted = (TestData){ data, sizeof(data) };
	CHECK_EQUAL(StartTestImport(handle, &Channel), IPC_SUCCESS);
	CHECK_EQUAL(ImportTestContent(handle, &Channel, &content, sizeof(data)), IPC_SUCCESS);
	// and with less data it is not the same content
	content.Encrypted.Size = 0x50;
	CHECK_EQUAL(ImportTestContent(handle, &Channel, &content, sizeof(data)), ES_HASH_MISMATCH);
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsCancelTitleImport), IPC_SUCCESS);
	EsStop();
	EsCheckResources(0, 0, 0);
}

static void TestUpdate(void)
{
	StartTestConsole();
	const s32 handle = EsOpen(0);

	CHECK_EQUAL(InstallTestTitle(handle, &NewChannel), IPC_SUCCESS);
	CheckInstalled(&NewChannel);
	// both versions have the same shared content
	CHECK_EQUAL(GetTestFileSize("/shared1/content.map"), 2 * sizeof(SharedContentEntry));

	CHECK_EQUAL(InstallTestTitle(handle, &Channel), ES_VERSION_DOWNGRADE);
	CHECK_EQUAL(InstallTestTitle(handle, &OldChannel), ES_VERSION_DOWNGRADE);
	CHECK_EQUAL(InstallTestTitle(handle, &OlderSystemMenu), ES_VERSION_DOWNGRADE);
	CHECK_EQUAL(InstallTestTitle(handle, &IosForNewBoot2), ES_BOOT2_TOO_OLD);
	CheckInstalled(&NewChannel);
	CheckInstalled(&SystemMenu);
	CheckInstalled(&Ios);
	EsCheckResources(0, 0, 0);

	// only the major version is compared
	NandRestore();
	CHECK_EQUAL(StartTestImport(handle, &OldChannel), IPC_SUCCESS);
	CHECK_EQUAL(ImportTestContent(handle, &OldChannel, &OldChannel.Contents[0], TEST_BUFFER_SIZE), IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsFinishTitleImport), IPC_SUCCESS);
	CheckInstalled(&OldChannel);
	EsStop();
}

static void TestSystemMenuNeedsIos(void)
{
	EsReset();
	EsStart();
	const s32 handle = EsOpen(0);

	CHECK_EQUAL(InstallWithTicket(handle, &SystemMenu), ES_REQUIRED_IOS_MISSING);
	CHECK_EQUAL(ImportTestTicket(handle, Ios.Ticket), IPC_SUCCESS);
	CHECK_EQUAL(InstallTestTitle(handle, &SystemMenu), FS_ENOENT);

	// an IOS always has to be complete
	CHECK_EQUAL(StartTestImport(handle, &Ios), IPC_SUCCESS);
	CHECK_EQUAL(ImportTestContent(handle, &Ios, &Ios.Contents[0], TEST_BUFFER_SIZE), IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsFinishTitleImport), ES_EINVAL);
	CHECK_EQUAL(InstallTestTitle(handle, &SystemMenu), FS_ENOENT);
	CHECK_EQUAL(InstallTestTitle(handle, &Ios), IPC_SUCCESS);
	CHECK_EQUAL(InstallTestTitle(handle, &SystemMenu), IPC_SUCCESS);

	NandWriteFile("/title/00000001/0000003a/content/00000003.bad", NULL, 0);
	CHECK_EQUAL(InstallTestTitle(handle, &SystemMenu), IPC_SUCCESS);
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestBrokenData(void)
{
	static u8 tmd[0x400] ALIGNED(0x40);
	TestTitle title = Channel;

	StartTestConsole();
	const s32 handle = EsOpen(0);
	const u32 changeCount = NandGetChangeCount();

	// one bit in every part of the tmd
	static const u16 offsets[] = { 0x03, 0x04, 0x103, 0x140, 0x18F, 0x1C0, 0x1DD, 0x1E1, 0x1F8, 0x273 };
	title.Tmd.Data = tmd;
	for (u32 index = 0; index < ARRAY_LENGTH(offsets); index++)
	{
		memcpy(tmd, Channel.Tmd.Data, Channel.Tmd.Size);
		tmd[offsets[index]] ^= 1;
		// nobody looks at the type of the signature
		CHECK((StartTestImport(handle, &title) == IPC_SUCCESS) == (offsets[index] == 0x03));
		if (offsets[index] == 0x03)
			CHECK_EQUAL(ES_CALL_EMPTY(handle, EsCancelTitleImport), IPC_SUCCESS);
	}

	memcpy(tmd, Channel.Tmd.Data, Channel.Tmd.Size);
	title.Tmd.Size = Channel.Tmd.Size - 4;
	CHECK_EQUAL(StartTestImport(handle, &title), ES_EINVAL);
	title.Tmd.Size = Channel.Tmd.Size + 0x24;
	CHECK_EQUAL(StartTestImport(handle, &title), ES_EINVAL);
	title.Tmd.Size = 0x1E0;
	CHECK_EQUAL(StartTestImport(handle, &title), ES_EINVAL);
	CHECK(NandGetChangeCount() != changeCount);
	CheckInstalled(&Channel);

	CHECK_EQUAL(StartTestImport(handle, &BrokenChannel), IPC_SUCCESS);
	CHECK_EQUAL(ImportTestContent(handle, &BrokenChannel, &BrokenChannel.Contents[0], TEST_BUFFER_SIZE), ES_HASH_MISMATCH);
	CHECK_EQUAL(GetTestFileSize("/tmp/00000000.app"), -1);
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsCancelTitleImport), IPC_SUCCESS);
	CheckInstalled(&Channel);

	// a title that nobody bought
	CHECK_EQUAL(InstallTestTitle(handle, &Data), ES_NO_TICKET);
	CHECK(!NandExists("/title/00010004"));
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestWrongOrder(void)
{
	const TitleID otherTitle = { Channel.Title.Type, Channel.Title.Id + 1 };
	const u32 wrongId = 9;
	s32 content;

	StartTestConsole();
	const s32 handle = EsOpen(0), otherHandle = EsOpen(0);
	const u32 id = Channel.Contents[0].Id;

	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsFinishTitleImport), ES_EINVAL);
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsCancelTitleImport), IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL(handle, EsStartContentImport, 2, 0, VALUE(Channel.Title), VALUE(id)), ES_EINVAL);
	CHECK_EQUAL(StartTestImport(handle, &Channel), IPC_SUCCESS);
	EsCheckResources(1, 0, 1);
	CHECK_EQUAL(ES_CALL(handle, EsStartContentImport, 2, 0, VALUE(otherTitle), VALUE(id)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsStartContentImport, 2, 0, VALUE(Channel.Title), VALUE(wrongId)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(otherHandle, EsStartContentImport, 2, 0, VALUE(Channel.Title), VALUE(id)), ES_EINVAL);

	content = ES_CALL(handle, EsStartContentImport, 2, 0, VALUE(Channel.Title), VALUE(id));
	CHECK(content >= 0);
	EsCheckResources(1, 1, 1);
	CHECK_EQUAL(ES_CALL(handle, EsStartContentImport, 2, 0, VALUE(Channel.Title), VALUE(id)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(otherHandle, EsImportContentData, 2, 0, VALUE(content), BUFFER(TestBuffer, 0x40)), ES_EINVAL);
	content++;
	CHECK_EQUAL(ES_CALL(handle, EsImportContentData, 2, 0, VALUE(content), BUFFER(TestBuffer, 0x40)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsFinishContentImport, 1, 0, VALUE(content)), ES_EINVAL);
	content--;
	CHECK_EQUAL(ES_CALL(handle, EsFinishContentImport, 1, 0, VALUE(content)), ES_HASH_MISMATCH);
	CHECK_EQUAL(ES_CALL(handle, EsFinishContentImport, 1, 0, VALUE(content)), ES_EINVAL);
	EsCheckResources(1, 0, 1);

	// the title can not be finished with a content that is still open
	content = ES_CALL(handle, EsStartContentImport, 2, 0, VALUE(Channel.Title), VALUE(id));
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsFinishTitleImport), ES_EINVAL);
	EsCheckResources(0, 0, 0);
	CHECK_EQUAL(InstallTestTitle(handle, &NewChannel), IPC_SUCCESS);
	CheckInstalled(&NewChannel);
	EsStop();
}

// A program that goes away in the middle of an import did not cancel it
static void TestAbandonedImport(void)
{
	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(InstallTestTitle(handle, &NewChannel), IPC_SUCCESS);
	CHECK_EQUAL(StartTestImport(handle, &NewChannel), IPC_SUCCESS);
	CHECK_EQUAL(EsClose(handle), IPC_SUCCESS);
	EsCheckResources(0, 0, 0);

	// the title is still the new one, so the old one can not take its place
	handle = EsOpen(0);
	CHECK_EQUAL(StartTestImport(handle, &Channel), ES_VERSION_DOWNGRADE);
	CheckInstalled(&NewChannel);
	EsStop();
}

// Without its IOS the system menu would never start again
static void TestSystemMenuNeedsWholeIos(void)
{
	StartTestConsole();
	const s32 handle = EsOpen(0);
	NandDelete("/title/00000001/0000003a/content/00000003.app");
	CHECK_EQUAL(StartTestImport(handle, &SystemMenu), ES_REQUIRED_IOS_BROKEN);
	CHECK_EQUAL(InstallTestTitle(handle, &Ios), IPC_SUCCESS);
	CHECK_EQUAL(InstallTestTitle(handle, &SystemMenu), IPC_SUCCESS);
	EsCheckResources(0, 0, 0);
	EsStop();
}

// Whatever ES was doing when the power went away, the console has one complete version of the title when it starts again
static void TestPowerLoss(void)
{
	u32 changes = 0;
	bool isFinished = false, wasNew = false;

	StartTestConsole();
	for (; !isFinished; changes++)
	{
		const s32 handle = EsOpen(0);
		NandSetChangeLimit(changes);
		isFinished = InstallTestTitle(handle, &NewChannel) == IPC_SUCCESS;
		EsStop();
		EsStart();

		const bool isNew = IsOnNand(&NewChannel);
		CheckInstalled(isNew ? &NewChannel : &Channel);
		CheckInstalled(&SystemMenu);
		CHECK(isNew || !wasNew);
		wasNew = isNew;
		EsStop();
		NandRestore();
		EsStart();
	}

	CHECK(wasNew);
	CHECK(changes > 20);
	EsStop();
}

// The same for a title that was not there
static void TestPowerLossOfNewTitle(void)
{
	bool isFinished = false;

	StartTestConsole();
	for (u32 changes = 0; !isFinished; changes++)
	{
		s32 handle = EsOpen(0);
		NandSetChangeLimit(changes);
		isFinished = InstallWithTicket(handle, &Data) == IPC_SUCCESS;
		EsStop();
		EsStart();

		// what is on the nand can not be in the way of the next try
		if (changes % 8 == 0 || isFinished)
		{
			handle = EsOpen(0);
			CHECK_EQUAL(InstallWithTicket(handle, &Data), IPC_SUCCESS);
			CheckInstalled(&Data);
		}
		EsStop();
		NandRestore();
		EsStart();
	}
	EsStop();
}

static s32 ExportTestContent(s32 handle, const TestTitle* title, const TestContent* content, u8* output, u32 pieceSize)
{
	const s32 contentHandle = ES_CALL(handle, EsStartContentExport, 2, 0, VALUE(title->Title), VALUE(content->Id));
	if (contentHandle < 0)
		return contentHandle;

	for (u32 offset = 0; offset < content->Plain.Size; offset += pieceSize)
	{
		const s32 ret =
		    ES_CALL(handle, EsExportContentData, 1, 1, VALUE(contentHandle), BUFFER(output + offset, pieceSize));
		if (ret != IPC_SUCCESS)
			return ret;
	}

	return ES_CALL(handle, EsFinishContentExport, 1, 0, VALUE(contentHandle));
}

static void CheckExport(s32 handle, const TestTitle* title, const u8* key)
{
	static u8 output[TEST_BUFFER_SIZE] ALIGNED(0x40), expected[TEST_BUFFER_SIZE] ALIGNED(0x40);
	static u8 exported[TEST_BUFFER_SIZE] ALIGNED(0x40);
	const TitleMetadata* tmd = (const TitleMetadata*)title->Tmd.Data;
	const u32 tooSmall = title->Tmd.Size - 1;

	CHECK_EQUAL(ES_CALL(handle, EsStartTitleExport, 1, 1, VALUE(title->Title), BUFFER(output, tooSmall)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsStartTitleExport, 1, 1, VALUE(title->Title), BUFFER(output, sizeof(output))), IPC_SUCCESS);
	CHECK_BYTES(output, title->Tmd.Data, title->Tmd.Size);
	for (u32 index = 0; index < title->ContentCount; index++)
	{
		const TestContent* content = &title->Contents[index];
		const u32 size = (content->Plain.Size + 0x1F) & ~0x1Fu;
		AESBlock iv = { 0 };

		memset(exported, 0, sizeof(exported));
		memset(expected, 0, sizeof(expected));
		memcpy(expected, content->Plain.Data, content->Plain.Size);
		memcpy(iv, &tmd->Contents[index].Index, sizeof(u16));
		SoftwareAesEncrypt(key, iv, expected, size, expected);
		CHECK_EQUAL(ExportTestContent(handle, title, content, exported, index % 2 == 0 ? size : 0x400), IPC_SUCCESS);
		CHECK_BYTES(exported, expected, size);
	}
	EsCheckResources(1, 0, key == ExportKey ? 0 : 1);
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsFinishTitleExport), IPC_SUCCESS);
	EsCheckResources(0, 0, 0);

	// and back again, that works without a ticket
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitle, 1, 0, VALUE(title->Title)), IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL(handle, EsStartTitleReimport, 1, 0, BUFFER(title->Tmd.Data, title->Tmd.Size)), IPC_SUCCESS);
	for (u32 index = 0; index < title->ContentCount; index++)
	{
		TestContent content = title->Contents[index];
		AESBlock iv = { 0 };

		content.Encrypted = (TestData){ exported, (content.Plain.Size + 0x1F) & ~0x1Fu };
		memset(expected, 0, sizeof(expected));
		memcpy(expected, content.Plain.Data, content.Plain.Size);
		memcpy(iv, &tmd->Contents[index].Index, sizeof(u16));
		SoftwareAesEncrypt(key, iv, expected, content.Encrypted.Size, exported);
		CHECK_EQUAL(ImportTestContent(handle, title, &content, 0x1000), IPC_SUCCESS);
	}
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsFinishTitleImport), IPC_SUCCESS);
	CheckInstalled(title);
	EsCheckResources(0, 0, 0);
}

static void TestExport(void)
{
	static const u8 zeroKey[sizeof(AESBlock)] = { 0 };
	const u32 id = 0;
	s32 content = 0;

	StartTestConsole();
	const s32 handle = EsOpen(0);
	CHECK_EQUAL(InstallWithTicket(handle, &Dlc), IPC_SUCCESS);
	CheckExport(handle, &Channel, ExportKey);
	CheckExport(handle, &Dlc, zeroKey);

	CHECK_EQUAL(ES_CALL(handle, EsStartTitleExport, 1, 1, VALUE(SystemMenu.Title), BUFFER(TestBuffer, sizeof(TestBuffer))),
	            ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsStartTitleReimport, 1, 0, BUFFER(SystemMenu.Tmd.Data, SystemMenu.Tmd.Size)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsStartContentExport, 2, 0, VALUE(Channel.Title), VALUE(id)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsExportContentData, 1, 1, VALUE(content), BUFFER(TestBuffer, 0x20)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsFinishContentExport, 1, 0, VALUE(content)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsStartTitleExport, 1, 1, VALUE(Channel.Title), BUFFER(TestBuffer, sizeof(TestBuffer))),
	            IPC_SUCCESS);
	content = ES_CALL(handle, EsStartContentExport, 2, 0, VALUE(Channel.Title), VALUE(id));
	CHECK(content >= 0);
	content = -1;
	CHECK_EQUAL(ES_CALL(handle, EsExportContentData, 1, 1, VALUE(content), BUFFER(TestBuffer, 0x20)), ES_EINVAL);
	EsStop();
}

static void TestDelete(void)
{
	const TitleID missingTitle = { 0x00010001, 0x4E4F4E45 }, boot2 = { SystemTitle, Boot2TitleId };
	const u32 id = Channel.Contents[0].Id;

	StartTestConsole();
	const s32 handle = EsOpen(0);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitle, 1, 0, VALUE(Ios.Title)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitle, 1, 0, VALUE(SystemMenu.Title)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitle, 1, 0, VALUE(Bc.Title)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitle, 1, 0, VALUE(boot2)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitle, 1, 0, VALUE(missingTitle)), FS_ENOENT);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitleContents, 1, 0, VALUE(Ios.Title)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitleContent, 2, 0, VALUE(Ios.Title), VALUE(id)), ES_EINVAL);

	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitleContent, 2, 0, VALUE(Channel.Title), VALUE(id)), IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitleContent, 2, 0, VALUE(Channel.Title), VALUE(id)), FS_ENOENT);
	CHECK(!NandExists(CHANNEL_CONTENT "/00000000.app") && NandExists(CHANNEL_CONTENT "/00000003.app"));
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitleContents, 1, 0, VALUE(Channel.Title)), IPC_SUCCESS);
	CHECK(!NandExists(CHANNEL_CONTENT "/00000003.app") && NandExists(CHANNEL_CONTENT "/title.tmd"));

	// the ticket and the shared contents stay
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitle, 1, 0, VALUE(Channel.Title)), IPC_SUCCESS);
	CHECK(!NandExists("/title/00010001") && NandExists("/title/00000001/00000002"));
	CHECK(NandExists("/ticket/00010001/54455354.tik") && NandExists("/shared1/00000001.app"));
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestTitleLists(void)
{
	TitleID titles[8];
	u32 count = 0;

	StartTestConsole();
	const s32 handle = EsOpen(0);
	CHECK_EQUAL(ImportTestTicket(handle, Data.Ticket), IPC_SUCCESS);
	CHECK_EQUAL(GetTestValue(handle, EsGetTitleCount, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 3);
	memset(titles, 0xEE, sizeof(titles));
	CHECK_EQUAL(ES_CALL(handle, EsGetTitles, 1, 1, VALUE(count), BUFFER(titles, count * sizeof(TitleID))), IPC_SUCCESS);
	CHECK_BYTES(&titles[0], &Channel.Title, sizeof(TitleID));
	CHECK_BYTES(&titles[1], &SystemMenu.Title, sizeof(TitleID));
	CHECK_BYTES(&titles[2], &Ios.Title, sizeof(TitleID));
	CHECK_EQUAL(titles[3].Id, 0xEEEEEEEE);
	CHECK_EQUAL(ES_CALL(handle, EsGetTitles, 1, 1, VALUE(count), BUFFER(titles, 8)), ES_EINVAL);
	// IOS writes one title more than there is room for
	count = 2;
	memset(titles, 0xEE, sizeof(titles));
	CHECK_EQUAL(ES_CALL(handle, EsGetTitles, 1, 1, VALUE(count), BUFFER(titles, 2 * sizeof(TitleID))), IPC_SUCCESS);
	CHECK_BYTES(&titles[2], &Ios.Title, sizeof(TitleID));
	count = 1;
	CHECK_EQUAL(ES_CALL(handle, EsGetTitles, 1, 1, VALUE(count), BUFFER(titles, 8)), ES_EINVAL);

	CHECK_EQUAL(GetTestValue(handle, EsGetOwnedTitleCount, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 4);
	CHECK_EQUAL(ES_CALL(handle, EsGetOwnedTitles, 1, 1, VALUE(count), BUFFER(titles, count * sizeof(TitleID))), IPC_SUCCESS);
	CHECK_BYTES(&titles[0], &Data.Title, sizeof(TitleID));
	CHECK_BYTES(&titles[3], &Ios.Title, sizeof(TitleID));

	char directory[0x1E];
	CHECK_EQUAL(ES_CALL(handle, EsGetDataDirectory, 1, 1, VALUE(Channel.Title), VALUE(directory)), IPC_SUCCESS);
	CHECK_EQUAL(strcmp(directory, "/title/00010001/54455354/data"), 0);
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestTmds(void)
{
	static TitleMetadataView view ALIGNED(0x40);
	u8* output = (u8*)&view;
	const TitleMetadata* tmd = (const TitleMetadata*)Channel.Tmd.Data;
	const TitleID missingTitle = { 0x00010001, 0x4E4F4E45 };
	const u32 viewSize = 0x5C + Channel.ContentCount * 0x10;
	u32 size = 0, viewSize2 = 0, ids[8] = { 0 };

	StartTestConsole();
	const s32 handle = EsOpen(0);
	CHECK_EQUAL(GetTestTitleValue(handle, EsGetStoredTmdSize, missingTitle, &size), FS_ENOENT);
	CHECK_EQUAL(GetTestTitleValue(handle, EsGetStoredTmdSize, Channel.Title, &size), IPC_SUCCESS);
	CHECK_EQUAL(size, Channel.Tmd.Size);
	CHECK_EQUAL(ES_CALL(handle, EsGetStoredTmd, 2, 1, VALUE(Channel.Title), VALUE(size), BUFFER(output, size)), IPC_SUCCESS);
	CHECK_BYTES(output, Channel.Tmd.Data, size);
	size -= 4;
	CHECK_EQUAL(ES_CALL(handle, EsGetStoredTmd, 2, 1, VALUE(Channel.Title), VALUE(size), BUFFER(output, size)), ES_EINVAL);

	CHECK_EQUAL(GetTestTitleValue(handle, EsGetStoredTmdViewSize, Channel.Title, &size), IPC_SUCCESS);
	CHECK_EQUAL(size, viewSize);
	memset(&view, 0xEE, sizeof(view));
	CHECK_EQUAL(ES_CALL(handle, EsGetStoredTmdView, 2, 1, VALUE(Channel.Title), VALUE(size), BUFFER(output, size)), IPC_SUCCESS);
	CHECK_BYTES(output + 4, Channel.Tmd.Data + 0x184, 0x54);
	CHECK_BYTES(output + 0x58, Channel.Tmd.Data + 0x1DC, 4);
	CHECK_EQUAL(view.Title.Id, Channel.Title.Id);
	for (u32 index = 0; index < Channel.ContentCount; index++)
		CHECK_BYTES(&view.Contents[index], &tmd->Contents[index], 0x10);
	CHECK_EQUAL(output[viewSize], 0xEE);

	// the same from a tmd that the ppc has
	CHECK_EQUAL(ES_CALL(handle, EsGetTmdViewSize, 1, 1, BUFFER(tmd, Channel.Tmd.Size), VALUE(viewSize2)), IPC_SUCCESS);
	CHECK_EQUAL(viewSize2, viewSize);
	CHECK_EQUAL(ES_CALL(handle, EsGetTmdView, 2, 1, BUFFER(tmd, Channel.Tmd.Size), VALUE(viewSize),
	                    BUFFER(TestBuffer, viewSize)),
	            IPC_SUCCESS);
	CHECK_BYTES(TestBuffer, output, viewSize);
	CHECK_EQUAL(ES_CALL(handle, EsGetTmdViewSize, 1, 1, BUFFER(tmd, Channel.Tmd.Size - 4), VALUE(viewSize2)), ES_EINVAL);
	viewSize2 = viewSize - 0x10;
	CHECK_EQUAL(ES_CALL(handle, EsGetTmdView, 2, 1, BUFFER(tmd, Channel.Tmd.Size), VALUE(viewSize2),
	                    BUFFER(TestBuffer, viewSize2)),
	            ES_EINVAL);
	// without a tmd it is about the title that runs, and there is none
	CHECK_EQUAL(ES_CALL(handle, EsGetTmdViewSize, 1, 1, BUFFER(NULL, 0), VALUE(viewSize2)), ES_EINVAL);

	NandWriteFile(CHANNEL_CONTENT "/00000003.bad", NULL, 0);
	CHECK_EQUAL(GetTestTitleValue(handle, EsGetTitleContentCount, Channel.Title, &size), IPC_SUCCESS);
	CHECK_EQUAL(size, 4);
	const u32 id = 2;
	CHECK_EQUAL(ES_CALL(handle, EsDeleteTitleContent, 2, 0, VALUE(Channel.Title), VALUE(id)), IPC_SUCCESS);
	CHECK_EQUAL(GetTestTitleValue(handle, EsGetTitleContentCount, Channel.Title, &size), IPC_SUCCESS);
	CHECK_EQUAL(size, 3);
	CHECK_EQUAL(ES_CALL(handle, EsGetTitleContents, 2, 1, VALUE(Channel.Title), VALUE(size), BUFFER(ids, 12)), IPC_SUCCESS);
	CHECK(ids[0] == 0 && ids[1] == 1 && ids[2] == 3);
	size = 0;
	CHECK_EQUAL(ES_CALL(handle, EsGetTmdContentCount, 1, 1, BUFFER(NewChannel.Tmd.Data, NewChannel.Tmd.Size), VALUE(size)),
	            IPC_SUCCESS);
	CHECK_EQUAL(size, 1);
	CHECK_EQUAL(ES_CALL(handle, EsGetTmdContents, 2, 1, BUFFER(NewChannel.Tmd.Data, NewChannel.Tmd.Size),
	                    VALUE(size), BUFFER(ids, 4)),
	            IPC_SUCCESS);
	CHECK(ids[0] == 1);
	size = 0;
	CHECK_EQUAL(ES_CALL(handle, EsGetTmdContents, 2, 1, BUFFER(NewChannel.Tmd.Data, NewChannel.Tmd.Size),
	                    VALUE(size), BUFFER(ids, 0)),
	            ES_EINVAL);
	EsCheckResources(0, 0, 0);
	EsStop();
}

void TestTitles(void)
{
	TestInstall();
	TestPieces();
	TestUpdate();
	TestSystemMenuNeedsIos();
	TestBrokenData();
	TestWrongOrder();
	TestAbandonedImport();
	TestSystemMenuNeedsWholeIos();
	TestExport();
	TestDelete();
	TestTitleLists();
	TestTmds();
}

void TestPowerLosses(void)
{
	TestPowerLoss();
	TestPowerLossOfNewTitle();
}
