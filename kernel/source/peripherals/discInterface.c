/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	discInterface - the parts of the hardware that the DI module controls with syscalls

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>

#include "core/gpio.h"
#include "core/hollywood.h"
#include "interrupt/irq.h"
#include "peripherals/discInterface.h"
#include "scheduler/threads.h"

#ifndef MIOS

// the other bits of these registers belong to other modules
static s32 ChangeBits(u32 address, u32 bits, bool isSet)
{
	const u32 interrupts = DisableInterrupts();
	s32 ret = IPC_EACCES;

	if (CurrentThread->ProcessId == DIId)
	{
		if (isSet)
			set32(address, bits);
		else
			clear32(address, bits);
		ret = IPC_SUCCESS;
	}

	RestoreInterrupts(interrupts);
	return ret;
}

static bool AreBitsSet(u32 address, u32 bits)
{
	return CurrentThread->ProcessId == DIId && (read32(address) & bits) != 0;
}

// a reset is active while its bit is cleared
s32 AssertDiReset(void)
{
	return ChangeBits(HW_RESETS, RSTB_DIRSTB, false);
}

s32 DeassertDiReset(void)
{
	return ChangeBits(HW_RESETS, RSTB_DIRSTB, true);
}

bool IsDiResetAsserted(void)
{
	return CurrentThread->ProcessId == DIId && !AreBitsSet(HW_RESETS, RSTB_DIRSTB);
}

// the pin turns the spinup off
s32 SetDiSpinup(bool isEnabled)
{
	return ChangeBits(HW_GPIO1OUT, GP_DISPIN, !isEnabled);
}

s32 SetDvdReadDisable(bool isDisabled)
{
	return ChangeBits(HW_DIFLAGS, DIFLAGS_NO_DVD, isDisabled);
}

bool GetDvdReadDisable(void)
{
	return AreBitsSet(HW_DIFLAGS, DIFLAGS_NO_DVD);
}

s32 SetEnableAhbPi2Di(bool isEnabled)
{
	return ChangeBits(HW_EXICTRL, EXICTRL_AHB_PI2DI, isEnabled);
}

bool GetEnableAhbPi2Di(void)
{
	return AreBitsSet(HW_EXICTRL, EXICTRL_AHB_PI2DI);
}

#endif
