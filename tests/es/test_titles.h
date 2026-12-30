/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	test_titles - signed titles to install, made by generate_vectors.py

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

typedef struct
{
	const u8* Data;
	u32 Size;
} TestData;

typedef struct
{
	u32 Id;
	TestData Plain;
	TestData Encrypted;
} TestContent;

typedef struct
{
	TitleID Title;
	TestData Tmd;
	TestData Ticket; // empty for another version of a title
	const TestContent* Contents;
	u32 ContentCount;
} TestTitle;

#define CONSOLE_KEY_ID 0x6AAB8C59

extern const TestData RootModulus, NgPrivateKey, NgSignature;
extern const TestData Certificates; // CA, CP and XS
extern const TestData CaCertificate, CpCertificate, XsCertificate, MsCertificate, NgCertificate;

extern const TestTitle Ios, IosForNewBoot2, Bc;
extern const TestTitle SystemMenu, OlderSystemMenu;
extern const TestTitle Channel, NewChannel, OldChannel, BrokenChannel;
extern const TestTitle Data; // its ticket can be used by the channel
extern const TestTitle Dlc, Demo, Disc;

// other tickets of the channel. The last one is a version 1 ticket
extern const TestData SecondChannelTicket, ConsoleTicket, Version1Ticket;
extern const TestData TicketOfCp; // signed with the wrong certificate
