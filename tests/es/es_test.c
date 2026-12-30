/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	es_test - ES with the crypto of the kernel, on a nand in memory

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <string.h>

#include "crypto/mock_console.h"
#include "es/es_client.h"
#include "es/es_tests.h"
#include "es/mock_nand.h"
#include "runtime/test.h"

static void TestDevice(void)
{
	s32 handles[3];

	EsReset();
	EsStart();
	CHECK_EQUAL(EsOpenPath("/dev/es/", 0), IPC_ENOENT);
	CHECK_EQUAL(EsOpenPath("/dev/e", 0), IPC_ENOENT);
	for (u32 index = 0; index < ARRAY_LENGTH(handles); index++) handles[index] = EsOpen(index);
	CHECK_EQUAL(EsOpenPath("/dev/es", 0), ES_FD_EXHAUSTED);

	CHECK_EQUAL(EsClose(handles[1]), IPC_SUCCESS);
	CHECK_EQUAL(EsClose(handles[1]), ES_EINVAL);
	CHECK_EQUAL(EsClose(handles[2] + 4), ES_EINVAL);
	CHECK_EQUAL(ES_CALL_EMPTY(handles[1], EsHasKoreanKey), ES_EINVAL);
	CHECK_EQUAL(EsOpenPath("/dev/es", 0), handles[1]);

	const IpcRequest request = { .Command = IOS_IOCTL, .FileDescriptor = handles[0] };
	CHECK_EQUAL(EsSendRequest(&request), IPC_EINVAL);
	EsStop();
	EsCheckResources(0, 0, 0);
}

// Without the right number of vectors, or with a size or an address that is wrong, a command does not do anything
static void TestVectors(void)
{
	static u32 words[6][64] ALIGNED(0x40);
	IoctlvMessageData vectors[6];

	StartTestConsole();
	const s32 handle = EsOpen(0);
	const u32 changeCount = NandGetChangeCount();

	for (u32 command = 0; command < EsCommandCount + 10; command++)
	{
		for (u32 index = 0; index < ARRAY_LENGTH(vectors); index++)
			vectors[index] = (IoctlvMessageData)BUFFER(words[index], 7);
		CHECK_EQUAL(EsIoctlv(handle, command, 6, 6, vectors), ES_EINVAL);
		for (u32 count = 0; count <= 6; count++)
		{
			// there is no command that wants 7 bytes, only the ones without a fixed size are left
			const s32 ret = EsIoctlv(handle, command, count, 0, vectors);
			CHECK(ret == ES_EINVAL || (count == 0 && command == EsHasKoreanKey) ||
			      (count == 0 && command == EsFinishTitleExport) || (count == 0 && command == EsLaunchBc) ||
			      (count == 0 && command == EsCancelTitleImport));
		}
	}

	CHECK_EQUAL(ES_CALL(handle, EsGetDeviceId, 0, 1, BUFFER(NULL, sizeof(u32))), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsGetDeviceId, 0, 1, BUFFER((u8*)words + 2, sizeof(u32))), ES_EINVAL);
	CHECK_EQUAL(ES_CALL(handle, EsGetDeviceId, 0, 1, BUFFER(words, sizeof(u32))), IPC_SUCCESS);
	CHECK_EQUAL(words[0][0], 0x12AB34CD);
	CHECK_EQUAL(EsIoctlv(handle, (u32)-1, 0, 0, NULL), ES_EINVAL);
	CHECK_EQUAL(NandGetChangeCount(), changeCount);
	CHECK_EQUAL(EsClose(handle), IPC_SUCCESS);
	EsCheckResources(0, 0, 0);
	EsStop();
}

// ---- commands that run out of memory at every place where that can happen

static s32 InstallTitle(s32 handle)
{
	const s32 ret = InstallWithTicket(handle, &Data);
	// a real program does this after an error, there is nothing to cancel after a success
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsCancelTitleImport), IPC_SUCCESS);
	return ret;
}

static s32 ExportTitle(s32 handle)
{
	const u32 id = Channel.Contents[0].Id;

	s32 ret = ES_CALL(handle, EsStartTitleExport, 1, 1, VALUE(Channel.Title), VALUE(TestBuffer));
	if (ret == IPC_SUCCESS)
	{
		const s32 content = ES_CALL(handle, EsStartContentExport, 2, 0, VALUE(Channel.Title), VALUE(id));
		CHECK_EQUAL(content, 0);
		ret = ES_CALL(handle, EsExportContentData, 1, 1, VALUE(content), VALUE(TestBuffer));
		CHECK_EQUAL(ES_CALL(handle, EsFinishContentExport, 1, 0, VALUE(content)), IPC_SUCCESS);
	}
	CHECK_EQUAL(ES_CALL_EMPTY(handle, EsFinishTitleExport), IPC_SUCCESS);
	return ret;
}

static s32 VerifyDisc(s32 handle)
{
	FinalShaHash hashes[2];
	u32 key;

	const s32 ret = VerifyTestDisc(handle, &Disc, &key, hashes);
	if (ret == IPC_SUCCESS)
		CHECK_EQUAL(ES_CALL(handle, EsDeleteStreamKey, 1, 0, VALUE(key)), IPC_SUCCESS);
	return ret;
}

static s32 ReadLists(s32 handle)
{
	TitleID titles[4];
	FinalShaHash hashes[2];
	const u32 titleCount = 3, hashCount = 2;
	u32 contentCount;

	s32 ret = ES_CALL(handle, EsGetTitles, 1, 1, VALUE(titleCount), BUFFER(titles, 3 * sizeof(TitleID)));
	if (ret == IPC_SUCCESS)
		ret = ES_CALL(handle, EsGetSharedContents, 1, 1, VALUE(hashCount), VALUE(hashes));
	if (ret == IPC_SUCCESS)
		ret = ES_CALL(handle, EsGetTmdContentCount, 1, 1, BUFFER(Channel.Tmd.Data, Channel.Tmd.Size), VALUE(contentCount));
	return ret;
}

static s32 DeleteChannel(s32 handle)
{
	const TitleMetadata* tmd = (const TitleMetadata*)Channel.Tmd.Data;
	const TicketView view = MakeTestView(Channel.Ticket);

	s32 ret = ES_CALL(handle, EsDeleteSharedContent, 1, 0, VALUE(tmd->Contents[1].Hash));
	if (ret == IPC_SUCCESS)
		ret = ES_CALL(handle, EsDeleteTitleContents, 1, 0, VALUE(Channel.Title));
	if (ret == IPC_SUCCESS)
		ret = ES_CALL(handle, EsDeleteTicket, 1, 0, VALUE(view));
	return ret;
}

static s32 LaunchChannel(s32 handle)
{
	return LaunchTestTitle(handle, &Channel);
}

static void TestNoMemory(void)
{
	static s32 (*const operations[])(s32 handle) = { InstallTitle, ExportTitle,   VerifyDisc,
		                                             ReadLists,    DeleteChannel, LaunchChannel };

	StartTestConsole();
	for (u32 operation = 0; operation < ARRAY_LENGTH(operations); operation++)
	{
		bool hadNoMemory = true;
		for (u32 count = 0; hadNoMemory; count++)
		{
			const s32 handle = EsOpen(DI_USER);
			EsSetAllocationLimit(count);
			const s32 ret = operations[operation](handle);
			hadNoMemory = EsHadNoMemory();
			EsSetAllocationLimit((u32)-1);
			CHECK_EQUAL(ret, hadNoMemory ? ES_ENOMEM : IPC_SUCCESS);
			if (hadNoMemory)
				EsCheckResources(0, 0, 0);
			EsStop();
			NandRestore();
			EsStart();
		}
	}
	EsStop();
}

int main(void)
{
	// the names are in the Makefile too
	if (TestIsPart("device"))
	{
		TestDevice();
		TestVectors();
	}
	if (TestIsPart("titles"))
		TestTitles();
	if (TestIsPart("power"))
		TestPowerLosses();
	if (TestIsPart("tickets"))
		TestTickets();
	if (TestIsPart("contents"))
		TestContents();
	if (TestIsPart("keys"))
		TestKeys();
	if (TestIsPart("launch"))
		TestLaunching();
	if (TestIsPart("memory"))
		TestNoMemory();

	TestPrint("es: %u bytes of its stack and %u of the stack of iosc\n", EsGetStackUse(), MockGetIoscStackUse());
	return TestFinish("es");
}
