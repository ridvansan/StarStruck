/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	es_client - the commands of ES, as a program on the ppc uses them

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es/mock_ios.h"
#include "es/test_titles.h"
#include "es_types.h"

typedef enum
{
	EsImportTicket = 0x01,
	EsStartTitleImport = 0x02,
	EsStartContentImport = 0x03,
	EsImportContentData = 0x04,
	EsFinishContentImport = 0x05,
	EsFinishTitleImport = 0x06,
	EsGetDeviceId = 0x07,
	EsLaunchTitle = 0x08,
	EsOpenContent = 0x09,
	EsReadContent = 0x0A,
	EsCloseContent = 0x0B,
	EsGetOwnedTitleCount = 0x0C,
	EsGetOwnedTitles = 0x0D,
	EsGetTitleCount = 0x0E,
	EsGetTitles = 0x0F,
	EsGetTitleContentCount = 0x10,
	EsGetTitleContents = 0x11,
	EsGetTicketViewCount = 0x12,
	EsGetTicketViews = 0x13,
	EsGetStoredTmdViewSize = 0x14,
	EsGetStoredTmdView = 0x15,
	EsGetConsumption = 0x16,
	EsDeleteTitle = 0x17,
	EsDeleteTicket = 0x18,
	EsGetTmdViewSize = 0x19,
	EsGetTmdView = 0x1A,
	EsGetTicketView = 0x1B,
	EsVerifyDisc = 0x1C,
	EsGetDataDirectory = 0x1D,
	EsGetDeviceCertificate = 0x1E,
	EsImportBoot = 0x1F,
	EsGetTitleId = 0x20,
	EsSetUser = 0x21,
	EsDeleteTitleContents = 0x22,
	EsSeekContent = 0x23,
	EsOpenTitleContent = 0x24,
	EsLaunchBc = 0x25,
	EsStartTitleExport = 0x26,
	EsStartContentExport = 0x27,
	EsExportContentData = 0x28,
	EsFinishContentExport = 0x29,
	EsFinishTitleExport = 0x2A,
	EsStartTitleReimport = 0x2B,
	EsEncrypt = 0x2C,
	EsDecrypt = 0x2D,
	EsGetBoot2Version = 0x2E,
	EsCancelTitleImport = 0x2F,
	EsSignData = 0x30,
	EsVerifySignedData = 0x31,
	EsGetTmdContentCount = 0x32,
	EsGetTmdContents = 0x33,
	EsGetStoredTmdSize = 0x34,
	EsGetStoredTmd = 0x35,
	EsGetSharedContentCount = 0x36,
	EsGetSharedContents = 0x37,
	EsDeleteSharedContent = 0x38,
	EsGetActiveTmdSize = 0x39,
	EsGetActiveTmd = 0x3A,
	EsVerifyDiscWithView = 0x3B,
	EsCreateStreamKey = 0x3C,
	EsDeleteStreamKey = 0x3D,
	EsDeleteTitleContent = 0x3E,
	EsGetV0TicketFromView = 0x40,
	EsGetProcessPriorities = 0x41,
	EsSetProcessPriorities = 0x42,
	EsGetTicketFromViewSize = 0x43,
	EsGetTicketFromView = 0x44,
	EsHasKoreanKey = 0x45,
	EsCommandCount = 0x46,
} EsCommand;

// ES_CALL(handle, EsReadContent, 1, 1, VALUE(content), BUFFER(data, size))
#define ES_CALL(handle, command, inputCount, ioCount, ...) \
	EsIoctlv(handle, command, inputCount, ioCount, (IoctlvMessageData[]){ __VA_ARGS__ })
#define ES_CALL_EMPTY(handle, command) EsIoctlv(handle, command, 0, 0, NULL)
#define BUFFER(data, size)             { (void*)(data), size }
#define VALUE(value)                   BUFFER(&(value), sizeof(value))

#define SYSTEM_MENU_USER               0x1000
// the size of a buffer that is big enough for everything in the tests
#define TEST_BUFFER_SIZE               0x5000

extern u8 TestBuffer[TEST_BUFFER_SIZE];

s32 ImportTestTicket(s32 handle, TestData ticket);
s32 StartTestImport(s32 handle, const TestTitle* title);
// Sends the data of a content in pieces
s32 ImportTestContent(s32 handle, const TestTitle* title, const TestContent* content, u32 pieceSize);
// Everything of a title without its ticket. Stops at the first error
s32 InstallTestTitle(s32 handle, const TestTitle* title);
s32 InstallWithTicket(s32 handle, const TestTitle* title);

// a console with an IOS, a system menu and a channel. ES is started, nobody has it open
void StartTestConsole(void);

// commands that give a u32
s32 GetTestValue(s32 handle, EsCommand command, u32* value);
s32 GetTestTitleValue(s32 handle, EsCommand command, TitleID title, u32* value);
u32 GetTestFileSize(const char* path);
void CheckTestFile(const char* path, TestData expected);
// Checks that the contents and the tmd of the title are on the nand, and nothing else
void CheckInstalled(const TestTitle* title);

TicketView MakeTestView(TestData ticket);
