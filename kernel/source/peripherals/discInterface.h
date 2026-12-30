/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	discInterface - the parts of the hardware that the DI module controls with syscalls

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#ifndef MIOS
// Syscalls of the DI module. For every other process they do nothing: the functions that change something return IPC_EACCES,
// the others false

s32 AssertDiReset(void);
s32 DeassertDiReset(void);
bool IsDiResetAsserted(void);
// whether the drive starts a disc after its next reset
s32 SetDiSpinup(bool isEnabled);
s32 SetDvdReadDisable(bool isDisabled);
bool GetDvdReadDisable(void);
s32 SetEnableAhbPi2Di(bool isEnabled);
bool GetEnableAhbPi2Di(void);
#endif
