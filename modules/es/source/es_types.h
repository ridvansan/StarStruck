/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the files and structures of titles

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>
#include <ios/aes.h>
#include <ios/certificate.h>
#include <ios/sha.h>

// Titles, tickets and tmds have u64s that are only aligned to 4 bytes
typedef u64 __attribute__((aligned(4))) WordAlignedU64;

typedef enum
{
	SystemTitle = 0x00000001,     // boot2, the system menu, the IOS', BC and MIOS
	ChannelTitle = 0x00010000,    // discs
	GameSaveTitle = 0x00010001,   // channels
	SysChannelTitle = 0x00010002, // system channels
	WiiWareTitle = 0x00010004,    // discs that installed a channel
	DLCTitle = 0x00010005,        // downloadable content
	HiddenTitle = 0x00010008,     // hidden channels
} TitleType;

// the ids of the titles in SystemTitle
enum
{
	Boot2TitleId = 0x01,
	SystemMenuTitleId = 0x02,
	FirstIosTitleId = 0x03,
	LastIosTitleId = 0xFF,
	BcTitleId = 0x100,
	MiosTitleId = 0x101,
};

typedef struct
{
	u32 Type;
	u32 Id;
} TitleID;
CHECK_SIZE(TitleID, 0x08);
CHECK_OFFSET(TitleID, 0x00, Type);
CHECK_OFFSET(TitleID, 0x04, Id);

// an entry of /sys/uid.sys
typedef struct
{
	TitleID Title;
	u32 UserId;
} TitleUIDEntry;
CHECK_SIZE(TitleUIDEntry, 0x0C);
CHECK_OFFSET(TitleUIDEntry, 0x08, UserId);

// ---- tickets

#define TICKET_LIMIT_COUNT 8

typedef enum
{
	NoLimit = 0,
	PlaytimeLimit = 1, // in seconds
	DisabledLimit = 3,
	LaunchCountLimit = 4,
} TicketLimitType;

typedef struct
{
	u32 Type;
	u32 Value;
} TicketLimit;
CHECK_SIZE(TicketLimit, 0x08);

// an entry of /sys/cc.sys, the value of a limit is what is used up
typedef struct
{
	WordAlignedU64 TicketId;
	TicketLimit Limits[TICKET_LIMIT_COUNT];
} TicketLimitEntry;
CHECK_SIZE(TicketLimitEntry, 0x48);

typedef struct
{
	SignatureRSA2048 Signature;
	u8 ServerPublicKey[60];
	u8 Version;
	u8 CaCrlVersion;
	u8 SignerCrlVersion;
	u8 TitleKey[sizeof(AESBlock)];
	u8 Padding;
	WordAlignedU64 TicketId;
	u32 DeviceId;
	TitleID Title;
	u16 AccessMask;
	u16 TitleVersion;
	u32 PermittedTitleId;
	u32 PermittedTitleMask;
	u8 CanExport;
	u8 CommonKeyIndex;
	u8 Unknown[0x30];
	u8 ContentAccess[0x40]; // one bit for every content, the lowest bit of a byte is the first
	u8 Padding2[2];
	TicketLimit Limits[TICKET_LIMIT_COUNT];
} Ticketv0;
CHECK_SIZE(Ticketv0, 0x2A4);
CHECK_OFFSET(Ticketv0, 0x180, ServerPublicKey);
CHECK_OFFSET(Ticketv0, 0x1BC, Version);
CHECK_OFFSET(Ticketv0, 0x1BF, TitleKey);
CHECK_OFFSET(Ticketv0, 0x1D0, TicketId);
CHECK_OFFSET(Ticketv0, 0x1D8, DeviceId);
CHECK_OFFSET(Ticketv0, 0x1DC, Title);
CHECK_OFFSET(Ticketv0, 0x1E4, AccessMask);
CHECK_OFFSET(Ticketv0, 0x1E6, TitleVersion);
CHECK_OFFSET(Ticketv0, 0x1E8, PermittedTitleId);
CHECK_OFFSET(Ticketv0, 0x1EC, PermittedTitleMask);
CHECK_OFFSET(Ticketv0, 0x1F0, CanExport);
CHECK_OFFSET(Ticketv0, 0x1F1, CommonKeyIndex);
CHECK_OFFSET(Ticketv0, 0x1F2, Unknown);
CHECK_OFFSET(Ticketv0, 0x222, ContentAccess);
CHECK_OFFSET(Ticketv0, 0x264, Limits);

// A version 1 ticket has sections with more rights behind this, TicketSize covers everything but the version 0 part
typedef struct
{
	Ticketv0 Base;
	u16 HeaderVersion;
	u16 HeaderSize;
	u32 TicketSize;
	u32 SectionsOffset;
	u16 SectionCount;
	u16 SectionSize;
	u32 Flags;
} Ticket;
CHECK_SIZE(Ticket, 0x2B8);
CHECK_OFFSET(Ticket, 0x2A8, TicketSize);

// what the ppc gets to see of a ticket
typedef struct
{
	u8 Version;
	u8 Padding[3];
	WordAlignedU64 TicketId;
	u32 DeviceId;
	TitleID Title;
	u16 AccessMask;
	u16 TitleVersion;
	u32 PermittedTitleId;
	u32 PermittedTitleMask;
	u8 CanExport;
	u8 CommonKeyIndex;
	u8 Unknown[0x30];
	u8 ContentAccess[0x40];
	u8 Padding2[2];
	TicketLimit Limits[TICKET_LIMIT_COUNT];
} TicketView;
CHECK_SIZE(TicketView, 0xD8);
CHECK_OFFSET(TicketView, 0x04, TicketId);
CHECK_OFFSET(TicketView, 0x0C, DeviceId);
CHECK_OFFSET(TicketView, 0x10, Title);
CHECK_OFFSET(TicketView, 0x18, AccessMask);
CHECK_OFFSET(TicketView, 0x1A, TitleVersion);
CHECK_OFFSET(TicketView, 0x1C, PermittedTitleId);
CHECK_OFFSET(TicketView, 0x20, PermittedTitleMask);
CHECK_OFFSET(TicketView, 0x24, CanExport);
CHECK_OFFSET(TicketView, 0x25, CommonKeyIndex);
CHECK_OFFSET(TicketView, 0x26, Unknown);
CHECK_OFFSET(TicketView, 0x56, ContentAccess);
CHECK_OFFSET(TicketView, 0x98, Limits);

// ---- title metadata

#define MAX_CONTENT_COUNT 512

// the bits of the type of a content
#define CONTENT_OPTIONAL  0x4000
#define CONTENT_SHARED    0x8000

typedef struct
{
	u32 ContentId;
	u16 Index;
	u16 Type;
	WordAlignedU64 Size;
	FinalShaHash Hash;
} TitleMetadataContent;
CHECK_SIZE(TitleMetadataContent, 0x24);
CHECK_OFFSET(TitleMetadataContent, 0x04, Index);
CHECK_OFFSET(TitleMetadataContent, 0x06, Type);
CHECK_OFFSET(TitleMetadataContent, 0x08, Size);
CHECK_OFFSET(TitleMetadataContent, 0x10, Hash);

typedef struct
{
	SignatureRSA2048 Signature;
	u8 Version;
	u8 CaCrlVersion;
	u8 SignerCrlVersion;
	u8 IsVwiiTitle;
	TitleID RequiredSystem; // the IOS of a title, 0 and the version of boot2 for an IOS
	TitleID Title;
	u32 TitleFlags;
	u16 GroupId;
	u16 Padding;
	u16 Region;
	u8 Ratings[16];
	u8 Reserved[12];
	u8 IpcMask[12];
	u8 Reserved2[18];
	u32 AccessRights;
	u16 TitleVersion;
	u16 ContentCount;
	u16 BootIndex;
	u16 MinorVersion;
	TitleMetadataContent Contents[MAX_CONTENT_COUNT]; // there are only ContentCount in the file
} TitleMetadata;
CHECK_SIZE(TitleMetadata, 0x1E4 + 512 * 0x24);
CHECK_OFFSET(TitleMetadata, 0x180, Version);
CHECK_OFFSET(TitleMetadata, 0x184, RequiredSystem);
CHECK_OFFSET(TitleMetadata, 0x18C, Title);
CHECK_OFFSET(TitleMetadata, 0x194, TitleFlags);
CHECK_OFFSET(TitleMetadata, 0x198, GroupId);
CHECK_OFFSET(TitleMetadata, 0x19A, Padding);
CHECK_OFFSET(TitleMetadata, 0x1BA, IpcMask);
CHECK_OFFSET(TitleMetadata, 0x1D8, AccessRights);
CHECK_OFFSET(TitleMetadata, 0x1DC, TitleVersion);
CHECK_OFFSET(TitleMetadata, 0x1DE, ContentCount);
CHECK_OFFSET(TitleMetadata, 0x1E0, BootIndex);
CHECK_OFFSET(TitleMetadata, 0x1E4, Contents);

typedef struct
{
	u32 ContentId;
	u16 Index;
	u16 Type;
	WordAlignedU64 Size;
} TitleMetadataViewContent;
CHECK_SIZE(TitleMetadataViewContent, 0x10);

// what the ppc gets to see of a tmd
typedef struct
{
	u8 Version;
	u8 Padding[3];
	TitleID RequiredSystem;
	TitleID Title;
	u32 TitleFlags;
	u16 GroupId;
	u8 Unknown[0x3E]; // everything from Padding up to AccessRights
	u16 TitleVersion;
	u16 ContentCount;
	TitleMetadataViewContent Contents[MAX_CONTENT_COUNT];
} TitleMetadataView;
CHECK_SIZE(TitleMetadataView, 0x5C + 512 * 0x10);
CHECK_OFFSET(TitleMetadataView, 0x04, RequiredSystem);
CHECK_OFFSET(TitleMetadataView, 0x0C, Title);
CHECK_OFFSET(TitleMetadataView, 0x14, TitleFlags);
CHECK_OFFSET(TitleMetadataView, 0x18, GroupId);
CHECK_OFFSET(TitleMetadataView, 0x1A, Unknown);
CHECK_OFFSET(TitleMetadataView, 0x58, TitleVersion);
CHECK_OFFSET(TitleMetadataView, 0x5A, ContentCount);
CHECK_OFFSET(TitleMetadataView, 0x5C, Contents);

// an entry of /shared1/content.map, the name is not terminated
#define SHARED_CONTENT_NAME_LENGTH 8

typedef struct
{
	char Name[SHARED_CONTENT_NAME_LENGTH];
	FinalShaHash Hash;
} SharedContentEntry;
CHECK_SIZE(SharedContentEntry, 0x1C);
