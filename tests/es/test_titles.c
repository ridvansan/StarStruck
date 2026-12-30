/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	test_titles - signed titles to install, made by generate_vectors.py

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include "es/test_titles.h"
#include "es_vectors.h"

// the kernel only trusts this key in a test, see --wrap in the Makefile
extern const u8 __wrap_RootKeyModulus[0x200] __attribute__((alias("RootModulusData")));
