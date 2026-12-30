/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	content_test - contents of titles and keys

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/keyring.h>
#include <fs/errors.h>
#include <string.h>

#include "es/es_client.h"
#include "es/es_tests.h"
#include "es/mock_nand.h"
#include "runtime/test.h"

#define CHANNEL_USER 0x1002

static s32 OpenTitleContent(s32 handle, const TestTitle* title, u32 index)
{
	const TicketView view = MakeTestView(title->Ticket);
	return ES_CALL(handle, EsOpenTitleContent, 3, 0, VALUE(title->Title), VALUE(view), VALUE(index));
}

static s32 SeekTestContent(s32 handle, s32 content, s32 offset, u32 mode)
{
	return ES_CALL(handle, EsSeekContent, 3, 0, VALUE(content), VALUE(offset), VALUE(mode));
}

static void TestReadContent(void)
{
	static u8 data[0x100] ALIGNED(0x40);
	const TestContent* expected = &Channel.Contents[0];
	u32 index = 0;

	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(ES_CALL(handle, EsOpenContent, 1, 0, VALUE(index)), ES_EINVAL);
	RunTestTitle(&Channel);
	handle = EsOpen(CHANNEL_USER);
	const s32 other = EsOpen(CHANNEL_USER + 1);

	s32 content = ES_CALL(handle, EsOpenContent, 1, 0, VALUE(index));
	CHECK_EQUAL(content, 0);
	CHECK_EQUAL(ES_CALL(other, EsOpenContent, 1, 0, VALUE(index)), ES_EACCES);
	index = 7;
	CHECK_EQUAL(ES_CALL(handle, EsOpenContent, 1, 0, VALUE(index)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsReadContent, 1, 1, VALUE(content), BUFFER(data, 0x30)), 0x30);
	CHECK_BYTES(data, expected->Plain.Data, 0x30);
	CHECK_EQUAL(ES_CALL(other, EsReadContent, 1, 1, VALUE(content), BUFFER(data, 0x30)), ES_EACCES);
	CHECK_EQUAL(SeekTestContent(other, content, 0, SeekSet), ES_EACCES);
	CHECK_EQUAL(ES_CALL(other, EsCloseContent, 1, 0, VALUE(content)), ES_EACCES);
	CHECK_EQUAL(SeekTestContent(handle, content, 10, SeekSet), 10);
	CHECK_EQUAL(SeekTestContent(handle, content, 5, SeekCur), 15);
	CHECK_EQUAL(ES_CALL(handle, EsReadContent, 1, 1, VALUE(content), BUFFER(data, sizeof(data))),
	            expected->Plain.Size - 15);
	CHECK_BYTES(data, expected->Plain.Data + 15, expected->Plain.Size - 15);
	CHECK_EQUAL(ES_CALL(handle, EsCloseContent, 1, 0, VALUE(content)), IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL(handle, EsCloseContent, 1, 0, VALUE(content)), IPC_EINVAL);
	content = 16;
	CHECK_EQUAL(ES_CALL(handle, EsReadContent, 1, 1, VALUE(content), BUFFER(data, 0x30)), ES_EINVAL);

	// a shared content is in another directory
	index = 1;
	content = ES_CALL(handle, EsOpenContent, 1, 0, VALUE(index));
	CHECK_EQUAL(ES_CALL(handle, EsReadContent, 1, 1, VALUE(content), BUFFER(TestBuffer, TEST_BUFFER_SIZE)),
	            Channel.Contents[1].Plain.Size);
	CHECK_BYTES(TestBuffer, Channel.Contents[1].Plain.Data, Channel.Contents[1].Plain.Size);
	CHECK_EQUAL(ES_CALL(handle, EsCloseContent, 1, 0, VALUE(content)), IPC_SUCCESS);

	for (u32 count = 0; count < 16; count++)
		CHECK_EQUAL(ES_CALL(handle, EsOpenContent, 1, 0, VALUE(index)), count);
	CHECK_EQUAL(ES_CALL(handle, EsOpenContent, 1, 0, VALUE(index)), FS_EFDEXHAUSTED);
	for (u32 count = 0; count < 16; count++)
		CHECK_EQUAL(ES_CALL(handle, EsCloseContent, 1, 0, VALUE(count)), IPC_SUCCESS);
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestContentOfOtherTitle(void)
{
	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(InstallWithTicket(handle, &Data), IPC_SUCCESS);
	const s32 systemMenu = EsOpen(SYSTEM_MENU_USER), other = EsOpen(CHANNEL_USER);

	s32 content = OpenTitleContent(handle, &Channel, 0);
	CHECK_EQUAL(content, 0);
	CHECK_EQUAL(ES_CALL(handle, EsCloseContent, 1, 0, VALUE(content)), IPC_SUCCESS);
	content = OpenTitleContent(systemMenu, &Channel, 0);
	CHECK_EQUAL(content, 0);
	CHECK_EQUAL(ES_CALL(systemMenu, EsCloseContent, 1, 0, VALUE(content)), IPC_SUCCESS);
	CHECK_EQUAL(OpenTitleContent(other, &Channel, 0), ES_EACCES);
	CHECK_EQUAL(OpenTitleContent(handle, &Demo, 0), ES_NO_TICKET);

	// a view with other rights than the ticket
	TicketView view = MakeTestView(Channel.Ticket);
	const u32 index = 0;
	view.PermittedTitleMask = 0xFFFFFFFF;
	CHECK_EQUAL(ES_CALL(other, EsOpenTitleContent, 3, 0, VALUE(Channel.Title), VALUE(view), VALUE(index)), ES_NO_TICKET);
	CHECK_EQUAL(ES_CALL(handle, EsOpenTitleContent, 3, 0, VALUE(Data.Title), VALUE(view), VALUE(index)), ES_EINVAL);

	CHECK_EQUAL(EsClose(other), IPC_SUCCESS);
	RunTestTitle(&Channel);
	handle = EsOpen(CHANNEL_USER);
	CHECK_EQUAL(OpenTitleContent(handle, &Data, 0), 0);
	EsStop();
}

static void TestSharedContents(void)
{
	FinalShaHash hashes[4];
	u32 count = 0;
	const TitleMetadata* channel = (const TitleMetadata*)Channel.Tmd.Data;
	const TitleMetadata* ios = (const TitleMetadata*)Ios.Tmd.Data;

	StartTestConsole();
	const s32 handle = EsOpen(0);
	CHECK_EQUAL(GetTestValue(handle, EsGetSharedContentCount, &count), IPC_SUCCESS);
	CHECK_EQUAL(count, 2);
	memset(hashes, 0xEE, sizeof(hashes));
	CHECK_EQUAL(ES_CALL(handle, EsGetSharedContents, 1, 1, VALUE(count), BUFFER(hashes, 2 * sizeof(FinalShaHash))), IPC_SUCCESS);
	CHECK_BYTES(hashes[0], ios->Contents[2].Hash, sizeof(FinalShaHash));
	CHECK_BYTES(hashes[1], channel->Contents[1].Hash, sizeof(FinalShaHash));
	CHECK_EQUAL(hashes[2][0], 0xEEEEEEEE);

	// the IOS needs the first one
	CHECK_EQUAL(ES_CALL(handle, EsDeleteSharedContent, 1, 0, VALUE(hashes[0])), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteSharedContent, 1, 0, VALUE(hashes[2])), FS_ENOENT);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteSharedContent, 1, 0, VALUE(hashes[1])), IPC_SUCCESS);
	CHECK(!NandExists("/shared1/00000001.app") && NandExists("/shared1/00000000.app"));
	CHECK_EQUAL(GetTestFileSize("/shared1/content.map"), sizeof(SharedContentEntry));
	CHECK_EQUAL(InstallTestTitle(handle, &Channel), IPC_SUCCESS);
	CheckTestFile("/shared1/00000001.app", Channel.Contents[1].Plain);
	EsCheckResources(0, 0, 0);

	// a content gets the first number that is free, and the map stays sorted
	SharedContentEntry entries[2] = { { .Hash = { 1 } }, { .Hash = { 3 } } };
	memcpy(entries[0].Name, "00000001", sizeof(entries[0].Name));
	memcpy(entries[1].Name, "00000003", sizeof(entries[1].Name));
	NandWriteFile("/shared1/content.map", entries, sizeof(entries));
	CHECK_EQUAL(InstallTestTitle(handle, &Channel), IPC_SUCCESS);
	CheckTestFile("/shared1/00000000.app", Channel.Contents[1].Plain);
	CHECK_EQUAL(InstallTestTitle(handle, &Ios), IPC_SUCCESS);
	CheckTestFile("/shared1/00000002.app", Ios.Contents[2].Plain);
	u32 size;
	const SharedContentEntry* map = NandGetFile("/shared1/content.map", &size);
	CHECK_EQUAL(size, 4 * sizeof(SharedContentEntry));
	for (u32 index = 0; index < 4; index++) CHECK_EQUAL(((const u8*)&map[index])[7], '0' + index);
	EsStop();
}

static void TestStreamKey(void)
{
	static u8 data[0x40] ALIGNED(0x40);
	const TicketView view = MakeTestView(Data.Ticket), channelView = MakeTestView(Channel.Ticket);
	const u32 changedId = Data.Title.Id;
	AESBlock iv = { 0 }, unusedIv;
	u32 key = 0;

	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(ImportTestTicket(handle, Data.Ticket), IPC_SUCCESS);
	CHECK_EQUAL(changedId, view.Title.Id);
	CHECK_EQUAL(ES_CALL(handle, EsCreateStreamKey, 2, 1, VALUE(view), BUFFER(Data.Tmd.Data, Data.Tmd.Size), VALUE(key)),
	            ES_EINVAL);
	RunTestTitle(&Channel);
	handle = EsOpen(CHANNEL_USER);
	const s32 other = EsOpen(CHANNEL_USER + 1);

	TicketView otherView = view;
	otherView.PermittedTitleId++;
	CHECK_EQUAL(ES_CALL(handle, EsCreateStreamKey, 2, 1, VALUE(otherView), BUFFER(Data.Tmd.Data, Data.Tmd.Size), VALUE(key)),
	            ES_EACCES);
	// the channel itself has no data to stream
	CHECK_EQUAL(ES_CALL(handle, EsCreateStreamKey, 2, 1, VALUE(channelView),
	                    BUFFER(Channel.Tmd.Data, Channel.Tmd.Size), VALUE(key)),
	            ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsCreateStreamKey, 2, 1, VALUE(view), BUFFER(Data.Tmd.Data, Data.Tmd.Size), VALUE(key)),
	            IPC_SUCCESS);
	EsCheckResources(0, 0, 1);
	CHECK_EQUAL(ES_CALL(other, EsDecrypt, 3, 2, VALUE(key), VALUE(unusedIv),
	                    BUFFER(Data.Contents[0].Encrypted.Data, 0x30), VALUE(iv), BUFFER(data, 0x30)),
	            ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsDecrypt, 3, 2, VALUE(key), VALUE(unusedIv),
	                    BUFFER(Data.Contents[0].Encrypted.Data, 0x30), VALUE(iv), BUFFER(data, 0x20)),
	            ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsDecrypt, 3, 2, VALUE(key), VALUE(unusedIv),
	                    BUFFER(Data.Contents[0].Encrypted.Data, 0x30), VALUE(iv), BUFFER(data, 0x30)),
	            IPC_SUCCESS);
	CHECK_BYTES(data, Data.Contents[0].Plain.Data, 0x30);
	memset(iv, 0, sizeof(iv));
	CHECK_EQUAL(ES_CALL(handle, EsEncrypt, 3, 2, VALUE(key), VALUE(unusedIv), BUFFER(data, 0x30), VALUE(iv),
	                    BUFFER(data, 0x30)),
	            IPC_SUCCESS);
	CHECK_BYTES(data, Data.Contents[0].Encrypted.Data, 0x30);
	CHECK_EQUAL(ES_CALL(handle, EsDeleteStreamKey, 1, 0, VALUE(key)), IPC_SUCCESS);
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestSign(void)
{
	static u8 text[] ALIGNED(0x40) = "signed by the channel";
	static u8 certificates[0x180 * 2 + 0x240 + 0x400] ALIGNED(0x40);
	u8 signature[60] ALIGNED(4);
	ECCCert certificate;

	StartTestConsole();
	s32 handle = EsOpen(0);
	CHECK_EQUAL(ES_CALL(handle, EsSignData, 1, 2, VALUE(text), VALUE(signature), VALUE(certificate)), ES_EINVAL);
	RunTestTitle(&Channel);
	handle = EsOpen(CHANNEL_USER);
	CHECK_EQUAL(ES_CALL(handle, EsSignData, 1, 2, VALUE(text), VALUE(signature), VALUE(certificate)), IPC_SUCCESS);
	CHECK_EQUAL(strcmp(certificate.Header.Name, "AP0001000154455354"), 0);
	CHECK_EQUAL(strcmp(certificate.Signature.Issuer, "Root-CA00000001-MS00000002-NG12ab34cd"), 0);

	// the title, the console, its maker and the root
	ECCCert device;
	CHECK_EQUAL(ES_CALL(handle, EsGetDeviceCertificate, 0, 1, VALUE(device)), IPC_SUCCESS);
	CHECK_BYTES(&device, NgCertificate.Data, sizeof(device));
	memcpy(certificates, &certificate, sizeof(certificate));
	memcpy(certificates + 0x180, &device, sizeof(device));
	memcpy(certificates + 0x300, MsCertificate.Data, MsCertificate.Size);
	memcpy(certificates + 0x540, CaCertificate.Data, CaCertificate.Size);
	CHECK_EQUAL(ES_CALL(handle, EsVerifySignedData, 3, 0, VALUE(text), VALUE(signature), VALUE(certificates)), IPC_SUCCESS);
	EsCheckResources(0, 0, 0);

	static const u16 offsets[] = { 0x10, 0x80, 0xC8, 0x110, 0x190, 0x200, 0x290, 0x310, 0x4D0, 0x550, 0x810 };
	for (u32 index = 0; index < ARRAY_LENGTH(offsets); index++)
	{
		certificates[offsets[index]] ^= 1;
		CHECK(ES_CALL(handle, EsVerifySignedData, 3, 0, VALUE(text), VALUE(signature), VALUE(certificates)) < 0);
		certificates[offsets[index]] ^= 1;
	}
	text[0] ^= 1;
	CHECK(ES_CALL(handle, EsVerifySignedData, 3, 0, VALUE(text), VALUE(signature), VALUE(certificates)) < 0);
	text[0] ^= 1;
	CHECK_EQUAL(ES_CALL(handle, EsVerifySignedData, 3, 0, VALUE(text), VALUE(signature), BUFFER(certificates, 0x540)),
	            ES_UNKNOWN_ISSUER);
	EsCheckResources(0, 0, 0);
	EsStop();
}

static void TestConsoleKeys(void)
{
	static u8 data[0x40] ALIGNED(0x40);
	AESBlock iv = { 0 }, unusedIv;
	u32 key = KEYRING_CONST_SD_PRIVATE_KEY, version = 0, priorities[4];
	const u32 count = 2, tooMany = 21;

	StartTestConsole();
	const s32 handle = EsOpen(CHANNEL_USER);
	CHECK_EQUAL(GetTestValue(handle, EsGetBoot2Version, &version), IPC_SUCCESS);
	CHECK_EQUAL(version, 4);
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsHasKoreanKey), IPC_SUCCESS);

	// everybody can use the key of the SD card, and nobody the others
	memset(data, 0x55, sizeof(data));
	CHECK_EQUAL(ES_CALL(handle, EsEncrypt, 3, 2, VALUE(key), VALUE(unusedIv), VALUE(data), VALUE(iv), VALUE(data)), IPC_SUCCESS);
	CHECK(data[0] != 0x55 && data[0x3F] != 0x55);
	memset(iv, 0, sizeof(iv));
	CHECK_EQUAL(ES_CALL(handle, EsDecrypt, 3, 2, VALUE(key), VALUE(unusedIv), VALUE(data), VALUE(iv), VALUE(data)), IPC_SUCCESS);
	CHECK(data[0] == 0x55 && data[0x3F] == 0x55);
	key = KEYRING_CONST_OTP_COMMON_KEY;
	CHECK_EQUAL(ES_CALL(handle, EsDecrypt, 3, 2, VALUE(key), VALUE(unusedIv), VALUE(data), VALUE(iv), VALUE(data)), ES_EINVAL);
	key = KEYRING_CONST_NG_PRIVATE_KEY;
	CHECK_EQUAL(ES_CALL(handle, EsDecrypt, 3, 2, VALUE(key), VALUE(unusedIv), VALUE(data), VALUE(iv), VALUE(data)), ES_EINVAL);

	memset(priorities, 0x22, sizeof(priorities));
	CHECK_EQUAL(ES_CALL(handle, EsSetProcessPriorities, 2, 0, VALUE(count), VALUE(priorities)), IPC_SUCCESS);
	CHECK_EQUAL(ES_CALL(handle, EsGetProcessPriorities, 1, 1, VALUE(count), VALUE(priorities)), IPC_SUCCESS);
	CHECK_EQUAL(priorities[0], 0x11111111);
	CHECK_EQUAL(ES_CALL(handle, EsGetProcessPriorities, 1, 1, VALUE(tooMany), VALUE(TestBuffer)), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsGetProcessPriorities, 1, 1, VALUE(count), BUFFER(priorities, 4)), ES_EINVAL);
	EsStop();
}

void TestContents(void)
{
	TestReadContent();
	TestContentOfOtherTitle();
	TestSharedContents();
}

void TestKeys(void)
{
	TestStreamKey();
	TestSign();
	TestConsoleKeys();
}
