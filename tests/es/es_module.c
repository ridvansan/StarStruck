/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	es_module - the entry point of ES, with another name

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

// ES has to start the system by itself in the test
#define NO_CHAINLOAD
#define main EsMain
#include "es.c"

void EsClearMemory(void)
{
	memset(Contexts, 0, sizeof(Contexts));
}
