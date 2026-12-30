/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	es_tests - the parts of the test of ES

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <ios/sha.h>

#include "es/test_titles.h"

#define DI_USER 3

void TestTitles(void);
void TestPowerLosses(void);
void TestTickets(void);
void TestContents(void);
void TestKeys(void);
void TestLaunching(void);

// Launches the title and starts IOS again, like a console does. Everyone who had ES open has to open it again
void RunTestTitle(const TestTitle* title);
s32 LaunchTestTitle(s32 handle, const TestTitle* title);
s32 VerifyTestDisc(s32 handle, const TestTitle* disc, u32* key, FinalShaHash* hashes);
