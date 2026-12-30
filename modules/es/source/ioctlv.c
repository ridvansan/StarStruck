/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the commands of /dev/es

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/syscalls.h>
#include <string.h>

#include "content/content.h"
#include "content/shared_content.h"
#include "content/stream_key.h"
#include "crypto/crypto.h"
#include "diverify/diverify.h"
#include "ioctlv.h"
#include "launch/active_title.h"
#include "launch/launch.h"
#include "ticket/limits.h"
#include "ticket/ticket.h"
#include "title/title.h"
#include "title_import/title_export.h"
#include "title_import/title_import.h"
#include "tmd/tmd.h"

#define MAX_VECTORS            6
#define ECC_SIGNATURE_SIZE     60
#define MAX_PROCESS_PRIORITIES 20

#define ANY_LENGTH             0
#define ALIGNED_VECTOR(index)  (1u << (index))
#define ALL_ALIGNED            0xFF
#define NONE_ALIGNED           0

// vectors are the inputs of a command, followed by the buffers that it fills
typedef s32 (*CommandHandler)(ESContext* context, const IoctlvMessageData* vectors);

typedef struct
{
	CommandHandler Handler;
	u8 InputCount;
	u8 IoCount;
	u8 AlignedVectors; // IOS does not check the alignment of every vector
	u16 Lengths[MAX_VECTORS];
} Command;

// ---- reading and writing the vectors. The memory belongs to the ppc and is not always aligned, so everything is copied

static u32 GetU32(const IoctlvMessageData* vector)
{
	u32 value;
	memcpy(&value, vector->Data, sizeof(value));
	return value;
}

static void SetU32(const IoctlvMessageData* vector, u32 value)
{
	memcpy(vector->Data, &value, sizeof(value));
}

static TitleID GetTitle(const IoctlvMessageData* vector)
{
	TitleID title;
	memcpy(&title, vector->Data, sizeof(title));
	return title;
}

static TicketView GetView(const IoctlvMessageData* vector)
{
	TicketView view;
	memcpy(&view, vector->Data, sizeof(view));
	return view;
}

// Has the buffer exactly the size for this many items
static bool IsList(const IoctlvMessageData* vector, u32 count, u32 itemSize)
{
	return vector->Data != NULL && vector->Length % itemSize == 0 && vector->Length / itemSize == count;
}

// Commands that give something with a size that is not known have a second command that only gives the size
static s32 ReturnSize(const IoctlvMessageData* vector, s32 ret, u32 size)
{
	if (ret == IPC_SUCCESS)
		SetU32(vector, size);

	return ret;
}

// ---- tickets

static s32 ImportTicketCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	return ImportTicket(vectors[0].Data, vectors[0].Length, vectors[1].Data, vectors[1].Length);
}

static s32 DeleteTicketCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	const TicketView view = GetView(&vectors[0]);
	return DeleteTicket(&view);
}

static s32 GetTicketViewCountCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = 0;
	const s32 ret = GetTicketViews(GetTitle(&vectors[0]), NULL, &count);
	return ReturnSize(&vectors[1], ret, count);
}

static s32 GetTicketViewsCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = GetU32(&vectors[1]);
	if (!IsList(&vectors[2], count, sizeof(TicketView)))
		return ES_EINVAL;

	return GetTicketViews(GetTitle(&vectors[0]), vectors[2].Data, &count);
}

static s32 GetTicketViewCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	Ticketv0 ticket;

	if (vectors[0].Length == sizeof(Ticketv0) && vectors[0].Data != NULL)
		memcpy(&ticket, vectors[0].Data, sizeof(ticket));
	else if (vectors[0].Length == 0 && ActiveTitle.Ticket != NULL)
		memcpy(&ticket, ActiveTitle.Ticket, sizeof(ticket));
	else
		return ES_EINVAL;

	GenerateTicketView(&ticket, vectors[1].Data);
	return IPC_SUCCESS;
}

static s32 GetV0TicketFromViewCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	const TicketView view = GetView(&vectors[0]);
	return GetV0TicketFromView(&view, vectors[1].Data);
}

static s32 GetTicketFromViewSizeCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	const TicketView view = GetView(&vectors[0]);
	u32 size = 0;
	const s32 ret = GetTicketFromView(&view, NULL, &size);
	return ReturnSize(&vectors[1], ret, size);
}

static s32 GetTicketFromViewCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	const TicketView view = GetView(&vectors[0]);
	u32 size = GetU32(&vectors[1]);
	if (!IsList(&vectors[2], size, sizeof(u8)))
		return ES_EINVAL;

	return GetTicketFromView(&view, vectors[2].Data, &size);
}

static s32 GetConsumptionCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = GetU32(&vectors[2]);
	u64 ticketId;

	memcpy(&ticketId, vectors[0].Data, sizeof(ticketId));
	if (vectors[1].Data != NULL && !IsList(&vectors[1], count, sizeof(TicketLimit)))
		return ES_EINVAL;

	const s32 ret = GetConsumption(ticketId, vectors[1].Data, &count);
	return ReturnSize(&vectors[2], ret, count);
}

// ---- tmds

// Without a tmd the command is about the active title
static bool IsTmdOrNothing(const IoctlvMessageData* vector)
{
	return vector->Data == NULL ? vector->Length == 0 : IsTmd(vector->Data, vector->Length);
}

static s32 GetTmdViewSizeCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 size = 0;
	if (!IsTmdOrNothing(&vectors[0]))
		return ES_EINVAL;

	const s32 ret = GenerateTmdView(vectors[0].Data, NULL, &size);
	return ReturnSize(&vectors[1], ret, size);
}

static s32 GetTmdViewCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 size = GetU32(&vectors[1]);
	if (!IsTmdOrNothing(&vectors[0]) || !IsList(&vectors[2], size, sizeof(u8)))
		return ES_EINVAL;

	return GenerateTmdView(vectors[0].Data, vectors[2].Data, &size);
}

static s32 GetStoredTmdViewSizeCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 size = 0;
	const s32 ret = GetStoredTmdView(GetTitle(&vectors[0]), NULL, &size);
	return ReturnSize(&vectors[1], ret, size);
}

static s32 GetStoredTmdViewCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 size = GetU32(&vectors[1]);
	if (!IsList(&vectors[2], size, sizeof(u8)))
		return ES_EINVAL;

	return GetStoredTmdView(GetTitle(&vectors[0]), vectors[2].Data, &size);
}

static s32 GetStoredTmdSizeCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 size = 0;
	const s32 ret = GetStoredTmd(GetTitle(&vectors[0]), NULL, &size);
	return ReturnSize(&vectors[1], ret, size);
}

static s32 GetStoredTmdCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 size = GetU32(&vectors[1]);
	if (!IsList(&vectors[2], size, sizeof(u8)))
		return ES_EINVAL;

	return GetStoredTmd(GetTitle(&vectors[0]), vectors[2].Data, &size);
}

static s32 GetActiveTmdSizeCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 size = 0;
	const s32 ret = GetActiveTitleTmd(NULL, &size);
	return ReturnSize(&vectors[0], ret, size);
}

static s32 GetActiveTmdCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 size = GetU32(&vectors[0]);
	return IsList(&vectors[1], size, sizeof(u8)) ? GetActiveTitleTmd(vectors[1].Data, &size) : ES_EINVAL;
}

// The count is also returned when there was an error, the list can still be used for the contents that were found
static s32 GetTitleContentCountCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = 0;
	const s32 ret = GetTitleContents(GetTitle(&vectors[0]), NULL, &count);
	SetU32(&vectors[1], count);
	return ret;
}

static s32 GetTitleContentsCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = GetU32(&vectors[1]);
	if (!IsList(&vectors[2], count, sizeof(u32)))
		return ES_EINVAL;

	return GetTitleContents(GetTitle(&vectors[0]), vectors[2].Data, &count);
}

static s32 GetTmdContentCountCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = 0;
	const s32 ret = GetTmdContents(vectors[0].Data, vectors[0].Length, NULL, &count);
	SetU32(&vectors[1], count);
	return ret;
}

static s32 GetTmdContentsCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = GetU32(&vectors[1]);
	if (!IsList(&vectors[2], count, sizeof(u32)))
		return ES_EINVAL;

	return GetTmdContents(vectors[0].Data, vectors[0].Length, vectors[2].Data, &count);
}

// ---- titles

static s32 GetTitleCountCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = 0;
	const s32 ret = GetTitles(NULL, &count);
	return ReturnSize(&vectors[0], ret, count);
}

static s32 GetTitlesCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = GetU32(&vectors[0]);
	return IsList(&vectors[1], count, sizeof(TitleID)) ? GetTitles(vectors[1].Data, &count) : ES_EINVAL;
}

static s32 GetOwnedTitleCountCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = 0;
	const s32 ret = GetOwnedTitles(NULL, &count);
	return ReturnSize(&vectors[0], ret, count);
}

static s32 GetOwnedTitlesCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = GetU32(&vectors[0]);
	return IsList(&vectors[1], count, sizeof(TitleID)) ? GetOwnedTitles(vectors[1].Data, &count) : ES_EINVAL;
}

static s32 DeleteTitleCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	return DeleteTitle(GetTitle(&vectors[0]));
}

static s32 DeleteTitleContentsCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	return DeleteTitleContents(GetTitle(&vectors[0]));
}

static s32 DeleteTitleContentCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	return DeleteTitleContent(GetTitle(&vectors[0]), GetU32(&vectors[1]));
}

static s32 GetDataDirectoryCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	GetDataDirectory(GetTitle(&vectors[0]), vectors[1].Data);
	return IPC_SUCCESS;
}

static s32 GetTitleIdCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	if (ActiveTitle.Tmd == NULL)
		return ES_EINVAL;

	memcpy(vectors[0].Data, &ActiveTitle.Tmd->Title, sizeof(TitleID));
	return IPC_SUCCESS;
}

static s32 SetUserCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return SetUserToTitle(context->UserId, GetTitle(&vectors[0]));
}

static s32 LaunchTitleCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	const TicketView view = GetView(&vectors[1]);
	return LaunchTitle(GetTitle(&vectors[0]), &view, false);
}

static s32 LaunchBcCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors UNUSED)
{
	return LaunchBc();
}

// ---- contents

static s32 OpenContentCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return OpenContent(context->UserId, GetU32(&vectors[0]));
}

static s32 OpenTitleContentCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	const TicketView view = GetView(&vectors[1]);
	return OpenTitleContent(context->UserId, GetTitle(&vectors[0]), &view, GetU32(&vectors[2]));
}

static s32 ReadContentCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return ReadContent(context->UserId, GetU32(&vectors[0]), vectors[1].Data, vectors[1].Length);
}

static s32 SeekContentCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return SeekContent(context->UserId, GetU32(&vectors[0]), (s32)GetU32(&vectors[1]), (SeekMode)GetU32(&vectors[2]));
}

static s32 CloseContentCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return CloseContent(context->UserId, GetU32(&vectors[0]));
}

static s32 GetSharedContentCountCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = 0;
	const s32 ret = GetSharedContents(NULL, &count);
	return ReturnSize(&vectors[0], ret, count);
}

static s32 GetSharedContentsCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 count = GetU32(&vectors[0]);
	return IsList(&vectors[1], count, sizeof(FinalShaHash)) ? GetSharedContents(vectors[1].Data, &count) : ES_EINVAL;
}

static s32 DeleteSharedContentCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	FinalShaHash hash;
	memcpy(hash, vectors[0].Data, sizeof(hash));
	return DeleteSharedContent(hash);
}

static s32 CreateStreamKeyCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	const TicketView view = GetView(&vectors[0]);
	u32 handle = NO_KEY;
	const s32 ret = CreateStreamKey(context->UserId, &view, vectors[1].Data, vectors[1].Length, &handle);
	return ReturnSize(&vectors[2], ret, handle);
}

static s32 DeleteStreamKeyCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	return DeleteStreamKey(GetU32(&vectors[0]));
}

// ---- import and export

// the third vector is a list of certificates that are not valid anymore, IOS never used it
static s32 StartTitleImportCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return StartTitleImport(&context->Transfer, vectors[0].Data, vectors[0].Length, vectors[1].Data,
	                        vectors[1].Length);
}

static s32 StartTitleReimportCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return StartTitleReimport(&context->Transfer, vectors[0].Data, vectors[0].Length);
}

static s32 StartContentImportCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return StartContentImport(&context->Transfer, GetTitle(&vectors[0]), GetU32(&vectors[1]));
}

static s32 ImportContentDataCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return ImportContentData(&context->Transfer, (s32)GetU32(&vectors[0]), vectors[1].Data, vectors[1].Length);
}

static s32 FinishContentImportCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return FinishContentImport(&context->Transfer, (s32)GetU32(&vectors[0]));
}

static s32 FinishTitleImportCommand(ESContext* context, const IoctlvMessageData* vectors UNUSED)
{
	return FinishTitleImport(&context->Transfer);
}

static s32 CancelTitleImportCommand(ESContext* context, const IoctlvMessageData* vectors UNUSED)
{
	return CancelTitleImport(&context->Transfer);
}

static s32 StartTitleExportCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return StartTitleExport(&context->Transfer, GetTitle(&vectors[0]), vectors[1].Data, vectors[1].Length);
}

static s32 StartContentExportCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return StartContentExport(&context->Transfer, GetTitle(&vectors[0]), GetU32(&vectors[1]));
}

static s32 ExportContentDataCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return ExportContentData(&context->Transfer, GetU32(&vectors[0]), vectors[1].Data, vectors[1].Length);
}

static s32 FinishContentExportCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	return FinishContentExport(&context->Transfer, GetU32(&vectors[0]));
}

static s32 FinishTitleExportCommand(ESContext* context, const IoctlvMessageData* vectors UNUSED)
{
	return FinishTitleExport(&context->Transfer);
}

// ---- discs

static bool IsDiscCommandAllowed(const ESContext* context, const IoctlvMessageData* vectors)
{
	return context->UserId == DI_USER_ID && vectors[3].Data != NULL && IsTmd(vectors[3].Data, vectors[3].Length) &&
	       IsList(&vectors[5], ((const TitleMetadata*)vectors[3].Data)->ContentCount, sizeof(FinalShaHash));
}

static s32 VerifyDiscCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	DiscInformation information = { .KeyHandle = NO_KEY, .Hashes = vectors[5].Data };
	if (!IsDiscCommandAllowed(context, vectors))
		return ES_EINVAL;

	const s32 ret = VerifyDisc(vectors[2].Data, vectors[3].Data, vectors[3].Length, vectors[0].Data,
	                           vectors[0].Length, &information);
	return ReturnSize(&vectors[4], ret, information.KeyHandle);
}

static s32 VerifyDiscWithViewCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	const TicketView view = GetView(&vectors[2]);
	DiscInformation information = { .KeyHandle = NO_KEY, .Hashes = vectors[5].Data };
	if (!IsDiscCommandAllowed(context, vectors))
		return ES_EINVAL;

	const s32 ret = VerifyDiscWithView(&view, vectors[3].Data, vectors[3].Length, vectors[0].Data,
	                                   vectors[0].Length, &information);
	return ReturnSize(&vectors[4], ret, information.KeyHandle);
}

// ---- the console and its keys

static s32 GetDeviceIdCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 deviceId = 0;
	const s32 ret = OSGetIOSCData(KEYRING_CONST_NG_ID, &deviceId);
	return ReturnSize(&vectors[0], ret, deviceId);
}

static s32 GetBoot2VersionCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u32 version = 0;
	const s32 ret = OSGetIOSCData(KEYRING_CONST_BOOT2_VERSION, &version);
	return ReturnSize(&vectors[0], ret, version);
}

static s32 GetDeviceCertificateCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	ECCCert certificate;
	const s32 ret = OSIOSCGetDeviceCertificate(&certificate);
	if (ret == IPC_SUCCESS)
		memcpy(vectors[0].Data, &certificate, sizeof(certificate));

	return ret;
}

static s32 HasKoreanKeyCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors UNUSED)
{
	return HasKoreanKey();
}

// the iv is there 2 times, IOS only uses the one that it can write to
static s32 EncryptCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	if (vectors[2].Length != vectors[4].Length)
		return ES_EINVAL;

	return EncryptWithKey(context->UserId, GetU32(&vectors[0]), vectors[3].Data, vectors[2].Data,
	                      vectors[2].Length, vectors[4].Data);
}

static s32 DecryptCommand(ESContext* context, const IoctlvMessageData* vectors)
{
	if (vectors[2].Length != vectors[4].Length)
		return ES_EINVAL;

	return DecryptWithKey(context->UserId, GetU32(&vectors[0]), vectors[3].Data, vectors[2].Data,
	                      vectors[2].Length, vectors[4].Data);
}

static s32 SignDataCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	ECCCert certificate;
	u8 signature[ECC_SIGNATURE_SIZE] ALIGNED(4);

	const s32 ret = SignData(vectors[0].Data, vectors[0].Length, signature, &certificate);
	if (ret != IPC_SUCCESS)
		return ret;

	memcpy(vectors[1].Data, signature, sizeof(signature));
	memcpy(vectors[2].Data, &certificate, sizeof(certificate));
	return IPC_SUCCESS;
}

static s32 VerifySignedDataCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	u8 signature[ECC_SIGNATURE_SIZE] ALIGNED(4);
	memcpy(signature, vectors[1].Data, sizeof(signature));
	return VerifySignedData(vectors[0].Data, vectors[0].Length, signature, vectors[2].Data, vectors[2].Length);
}

// ---- priorities of the modules. IOS does not check the length of the list

static s32 GetProcessPrioritiesCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	ProcessPriority priorities[MAX_PROCESS_PRIORITIES];
	const u32 count = GetU32(&vectors[0]);
	if (count > MAX_PROCESS_PRIORITIES || vectors[1].Length < count * sizeof(ProcessPriority))
		return ES_EINVAL;

	memcpy(priorities, vectors[1].Data, count * sizeof(ProcessPriority));
	const s32 ret = OSGetProcessPriorities(priorities, count);
	if (ret == IPC_SUCCESS)
		memcpy(vectors[1].Data, priorities, count * sizeof(ProcessPriority));

	return ret;
}

static s32 SetProcessPrioritiesCommand(ESContext* context UNUSED, const IoctlvMessageData* vectors)
{
	ProcessPriority priorities[MAX_PROCESS_PRIORITIES];
	const u32 count = GetU32(&vectors[0]);
	if (count > MAX_PROCESS_PRIORITIES || vectors[1].Length < count * sizeof(ProcessPriority))
		return ES_EINVAL;

	memcpy(priorities, vectors[1].Data, count * sizeof(ProcessPriority));
	return OSSetProcessPriorities(priorities, count);
}

// ---- the table

// 0x1F installs a new boot2. A mistake in that makes a console useless and nobody could test it yet, so it is not there.
// 0x3F does not exist in IOS either
// clang-format off
static const Command Commands[] = {
	[0x01] = { ImportTicketCommand, 3, 0, NONE_ALIGNED, { 0 } },
	[0x02] = { StartTitleImportCommand, 4, 0, ALIGNED_VECTOR(3), { ANY_LENGTH, ANY_LENGTH, ANY_LENGTH, sizeof(u32) } },
	[0x03] = { StartContentImportCommand, 2, 0, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x04] = { ImportContentDataCommand, 2, 0, ALL_ALIGNED, { sizeof(u32) } },
	[0x05] = { FinishContentImportCommand, 1, 0, ALL_ALIGNED, { sizeof(u32) } },
	[0x06] = { FinishTitleImportCommand, 0, 0, NONE_ALIGNED, { 0 } },
	[0x07] = { GetDeviceIdCommand, 0, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x08] = { LaunchTitleCommand, 2, 0, ALL_ALIGNED, { sizeof(TitleID), sizeof(TicketView) } },
	[0x09] = { OpenContentCommand, 1, 0, ALL_ALIGNED, { sizeof(u32) } },
	[0x0A] = { ReadContentCommand, 1, 1, ALIGNED_VECTOR(0), { sizeof(u32) } },
	[0x0B] = { CloseContentCommand, 1, 0, ALL_ALIGNED, { sizeof(u32) } },
	[0x0C] = { GetOwnedTitleCountCommand, 0, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x0D] = { GetOwnedTitlesCommand, 1, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x0E] = { GetTitleCountCommand, 0, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x0F] = { GetTitlesCommand, 1, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x10] = { GetTitleContentCountCommand, 1, 1, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x11] = { GetTitleContentsCommand, 2, 1, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x12] = { GetTicketViewCountCommand, 1, 1, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x13] = { GetTicketViewsCommand, 2, 1, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x14] = { GetStoredTmdViewSizeCommand, 1, 1, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x15] = { GetStoredTmdViewCommand, 2, 1, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x16] = { GetConsumptionCommand, 1, 2, ALL_ALIGNED, { sizeof(u64), ANY_LENGTH, sizeof(u32) } },
	[0x17] = { DeleteTitleCommand, 1, 0, ALL_ALIGNED, { sizeof(TitleID) } },
	[0x18] = { DeleteTicketCommand, 1, 0, ALL_ALIGNED, { sizeof(TicketView) } },
	[0x19] = { GetTmdViewSizeCommand, 1, 1, ALL_ALIGNED, { ANY_LENGTH, sizeof(u32) } },
	[0x1A] = { GetTmdViewCommand, 2, 1, ALL_ALIGNED, { ANY_LENGTH, sizeof(u32) } },
	[0x1B] = { GetTicketViewCommand, 1, 1, ALIGNED_VECTOR(1), { ANY_LENGTH, sizeof(TicketView) } },
	[0x1C] = { VerifyDiscCommand, 4, 2, ALIGNED_VECTOR(3), { ANY_LENGTH, ANY_LENGTH, sizeof(Ticketv0), ANY_LENGTH, sizeof(u32) } },
	[0x1D] = { GetDataDirectoryCommand, 1, 1, ALIGNED_VECTOR(0), { sizeof(TitleID), DATA_DIRECTORY_LENGTH } },
	[0x1E] = { GetDeviceCertificateCommand, 0, 1, NONE_ALIGNED, { sizeof(ECCCert) } },
	[0x20] = { GetTitleIdCommand, 0, 1, ALL_ALIGNED, { sizeof(TitleID) } },
	[0x21] = { SetUserCommand, 1, 0, ALL_ALIGNED, { sizeof(TitleID) } },
	[0x22] = { DeleteTitleContentsCommand, 1, 0, ALL_ALIGNED, { sizeof(TitleID) } },
	[0x23] = { SeekContentCommand, 3, 0, ALL_ALIGNED, { sizeof(u32), sizeof(u32), sizeof(u32) } },
	[0x24] = { OpenTitleContentCommand, 3, 0, ALL_ALIGNED, { sizeof(TitleID), sizeof(TicketView), sizeof(u32) } },
	[0x25] = { LaunchBcCommand, 0, 0, NONE_ALIGNED, { 0 } },
	[0x26] = { StartTitleExportCommand, 1, 1, ALL_ALIGNED, { sizeof(TitleID) } },
	[0x27] = { StartContentExportCommand, 2, 0, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x28] = { ExportContentDataCommand, 1, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x29] = { FinishContentExportCommand, 1, 0, ALL_ALIGNED, { sizeof(u32) } },
	[0x2A] = { FinishTitleExportCommand, 0, 0, NONE_ALIGNED, { 0 } },
	[0x2B] = { StartTitleReimportCommand, 1, 0, NONE_ALIGNED, { 0 } },
	[0x2C] = { EncryptCommand, 3, 2, ALIGNED_VECTOR(0), { sizeof(u32), sizeof(AESBlock), ANY_LENGTH, sizeof(AESBlock) } },
	[0x2D] = { DecryptCommand, 3, 2, ALIGNED_VECTOR(0), { sizeof(u32), sizeof(AESBlock), ANY_LENGTH, sizeof(AESBlock) } },
	[0x2E] = { GetBoot2VersionCommand, 0, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x2F] = { CancelTitleImportCommand, 0, 0, NONE_ALIGNED, { 0 } },
	[0x30] = { SignDataCommand, 1, 2, NONE_ALIGNED, { ANY_LENGTH, ECC_SIGNATURE_SIZE, sizeof(ECCCert) } },
	[0x31] = { VerifySignedDataCommand, 3, 0, NONE_ALIGNED, { ANY_LENGTH, ECC_SIGNATURE_SIZE } },
	[0x32] = { GetTmdContentCountCommand, 1, 1, ALL_ALIGNED, { ANY_LENGTH, sizeof(u32) } },
	[0x33] = { GetTmdContentsCommand, 2, 1, ALL_ALIGNED, { ANY_LENGTH, sizeof(u32) } },
	[0x34] = { GetStoredTmdSizeCommand, 1, 1, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x35] = { GetStoredTmdCommand, 2, 1, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x36] = { GetSharedContentCountCommand, 0, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x37] = { GetSharedContentsCommand, 1, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x38] = { DeleteSharedContentCommand, 1, 0, ALL_ALIGNED, { sizeof(FinalShaHash) } },
	[0x39] = { GetActiveTmdSizeCommand, 0, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x3A] = { GetActiveTmdCommand, 1, 1, ALL_ALIGNED, { sizeof(u32) } },
	[0x3B] = { VerifyDiscWithViewCommand, 4, 2, ALIGNED_VECTOR(3), { ANY_LENGTH, ANY_LENGTH, sizeof(TicketView), ANY_LENGTH, sizeof(u32) } },
	[0x3C] = { CreateStreamKeyCommand, 2, 1, ALIGNED_VECTOR(1), { sizeof(TicketView), ANY_LENGTH, sizeof(u32) } },
	[0x3D] = { DeleteStreamKeyCommand, 1, 0, ALL_ALIGNED, { sizeof(u32) } },
	[0x3E] = { DeleteTitleContentCommand, 2, 0, ALL_ALIGNED, { sizeof(TitleID), sizeof(u32) } },
	[0x40] = { GetV0TicketFromViewCommand, 1, 1, ALL_ALIGNED, { sizeof(TicketView), sizeof(Ticketv0) } },
	[0x41] = { GetProcessPrioritiesCommand, 1, 1, NONE_ALIGNED, { sizeof(u32) } },
	[0x42] = { SetProcessPrioritiesCommand, 2, 0, NONE_ALIGNED, { sizeof(u32) } },
	[0x43] = { GetTicketFromViewSizeCommand, 1, 1, ALL_ALIGNED, { sizeof(TicketView), sizeof(u32) } },
	[0x44] = { GetTicketFromViewCommand, 2, 1, ALL_ALIGNED, { sizeof(TicketView), sizeof(u32) } },
	[0x45] = { HasKoreanKeyCommand, 0, 0, NONE_ALIGNED, { 0 } },
};
// clang-format on

static bool AreVectorsValid(const Command* command, const IoctlvMessage* message)
{
	if (message->InputArgc != command->InputCount || message->IoArgc != command->IoCount)
		return false;

	for (u32 index = 0; index < (u32)command->InputCount + command->IoCount; index++)
	{
		const IoctlvMessageData* vector = &message->MessageData[index];
		const u32 length = command->Lengths[index];

		if ((command->AlignedVectors & ALIGNED_VECTOR(index)) != 0 && ((u32)vector->Data & (sizeof(u32) - 1)) != 0)
			return false;

		if (length != ANY_LENGTH && (vector->Length != length || vector->Data == NULL))
			return false;
	}

	return true;
}

s32 HandleIoctlv(ESContext* context, const IoctlvMessage* message)
{
	if (message->Ioctl >= ARRAY_LENGTH(Commands) || Commands[message->Ioctl].Handler == NULL)
		return ES_EINVAL;

	const Command* command = &Commands[message->Ioctl];
	return AreVectorsValid(command, message) ? command->Handler(context, message->MessageData) : ES_EINVAL;
}
