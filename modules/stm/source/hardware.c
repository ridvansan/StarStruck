/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	hardware - Hollywood GPIO, LED, VI dimming, reset and power transitions for STM

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "stm.h"

static void StmUpdateLedTimer(StmState* state)
{
	if (state->LedTimerId < 0)
		return;

	// A running timer ignores a restart and would keep its old period
	OSStopTimer(state->LedTimerId);

	if (state->LedFlashPattern != 0)
		OSRestartTimer(state->LedTimerId, STM_LED_FLASH_PERIOD_US, STM_LED_FLASH_PERIOD_US);
	else if (state->LedMode == STM_LED_DIM)
		OSRestartTimer(state->LedTimerId, STM_LED_PWM_TICK_US, STM_LED_PWM_TICK_US);
}

void StmHardwareInit(StmState* state)
{
	// Ensure GP_SLOTLED is enabled as an output on the PPC-shared GPIO bank (GPIO1B)
	set32(STM_HW_GPIO1ENABLE, STM_GP_SLOTLED);
	set32(STM_HW_GPIO1BDIR, STM_GP_SLOTLED);

	// Make sure power button GPIO interrupt is enabled
	set32(STM_HW_GPIO1INTENABLE, STM_GP_POWER);
	set32(STM_HW_GPIO1INTLVL, STM_GP_POWER);

	state->LedMode = STM_LED_OFF;
	state->LedFlashPattern = 0;
	state->LedTickCount = 0;
	state->IsIdle = false;
}

void StmSetSlotLed(bool enabled)
{
	if (enabled)
		set32(STM_HW_GPIO1BOUT, STM_GP_SLOTLED);
	else
		clear32(STM_HW_GPIO1BOUT, STM_GP_SLOTLED);
}

bool StmGetSlotLed(void)
{
	return (read32(STM_HW_GPIO1BOUT) & STM_GP_SLOTLED) != 0;
}

void StmApplyLedMode(StmState* state, u32 mode)
{
	state->LedMode = mode;
	state->LedTickCount = 0;

	if (state->LedFlashPattern == 0)
	{
		if (mode == STM_LED_BRIGHT)
			StmSetSlotLed(true);
		else if (mode == STM_LED_OFF)
			StmSetSlotLed(false);
		else
			StmSetSlotLed(true); // First PWM tick starts lit
	}

	StmUpdateLedTimer(state);
}

void StmApplyLedFlash(StmState* state, u32 pattern)
{
	state->LedFlashPattern = pattern;
	state->LedTickCount = 0;

	if (pattern != 0)
	{
		StmSetSlotLed(true);
	}
	else
	{
		StmSetSlotLed(state->LedMode == STM_LED_BRIGHT);
	}

	StmUpdateLedTimer(state);
}

void StmHandleLedTimerTick(StmState* state)
{
	state->LedTickCount++;

	if (state->LedFlashPattern != 0)
	{
		// Toggle slot LED every tick while flashing is active
		StmSetSlotLed((state->LedTickCount & 1U) == 0);
	}
	else if (state->LedMode == STM_LED_DIM)
	{
		// Low duty cycle software PWM (1/8) for dim illumination
		StmSetSlotLed((state->LedTickCount % STM_LED_PWM_STEPS) == 0);
	}
}

void StmSetViDimming(const StmDimmingRequest* request, StmDimmingReply* reply)
{
	const u32 registers[STM_DIMMING_REGISTERS] = { STM_HW_VIDIM, STM_HW_UNKNOWN20, STM_HW_UNKNOWN28 };

	memset(reply, 0, sizeof(*reply));
	for (u32 i = 0; i < STM_DIMMING_REGISTERS; i++)
	{
		const u32 keepMask = request->KeepMasks[i];

		reply->PreviousValues[i] = read32(registers[i]);
		if (keepMask == 0xFFFFFFFFU)
			continue;

		write32(registers[i], (reply->PreviousValues[i] & keepMask) | (request->Values[i] & ~keepMask));
		reply->ChangedRegisters |= 1U << i;
	}
}

void StmTriggerHotReset(void)
{
	StmSetSlotLed(false);
	clear32(STM_HW_RESETS, STM_RSTBINB);
}

void StmTriggerShutdown(StmState* state)
{
	state->LedFlashPattern = 0;
	state->LedMode = STM_LED_OFF;
	StmUpdateLedTimer(state);

	// Turn off slot LED, sensor bar, and fan, then assert hardware power-off
	clear32(STM_HW_GPIO1BOUT, STM_GP_SLOTLED | STM_GP_SENSORBAR);
	clear32(STM_HW_GPIO1OUT, STM_GP_FAN);
	set32(STM_HW_GPIO1OUT, STM_GP_SHUTDOWN);
}

// Leaves only IOS running. The bits of the configuration that stop clocks are ignored: nothing goes wrong without
// them, the console only needs more power
void StmTriggerIdleMode(StmState* state, u32 config)
{
	state->IsIdle = true;
	state->LedFlashPattern = 0;
	state->LedMode = STM_LED_OFF;
	StmUpdateLedTimer(state);

	// Broadway has to be in reset before its power and the fan are turned off
	write32(STM_HW_RESETS, STM_IDLE_RESETS);
	if (config & STM_IDLE_SOLID_VIDEO)
		write32(STM_HW_VISOLID, STM_IDLE_VISOLID);

	clear32(STM_HW_GPIO1BOUT, STM_GP_SLOTLED | STM_GP_SENSORBAR);
	if (config & STM_IDLE_BROADWAY_OFF)
		clear32(STM_HW_GPIO1OUT, STM_GP_DCDC);
	if (config & STM_IDLE_FAN_OFF)
		clear32(STM_HW_GPIO1OUT, STM_GP_FAN);
}

// What ran before the idle mode is gone, so the console has to start again
void StmTriggerWakeup(StmState* state)
{
	state->IsIdle = false;
	set32(STM_HW_GPIO1OUT, STM_GP_FAN | STM_GP_DCDC);
	StmTriggerHotReset();
}
