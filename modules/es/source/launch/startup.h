/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - what ES does when IOS starts

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// Creates the directories of the nand, starts the other modules of this IOS and the title that has to run
void StartSystem(void);

// A disc gets the rights to the devices of the ppc when nothing else was started. This only works for the first disc
s32 GiveRightsToFirstDisc(const TitleMetadata* tmd, bool* wasFirst);
