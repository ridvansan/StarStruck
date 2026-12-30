/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_prng - the random number generator of iosc

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

// seed is the boot counter from the seeprom, it makes the numbers different on every boot
void SetRandomSeed(u32 seed);
s32 GenerateRandomBytes(void* out, u32 size);
