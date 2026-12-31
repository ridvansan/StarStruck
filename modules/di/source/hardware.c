/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	hardware - Hollywood Drive Interface register access and DMA transfers

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/errno.h>
#include <ios/processor.h>
#include <ios/syscalls.h>

#include "di.h"

#ifdef DI_TEST_BUILD
void DiMockWrite32(u32 reg, u32 val);
static inline void DiRegWrite(u32 reg, u32 val)
{
	DiMockWrite32(reg, val);
}
#else
static inline void DiRegWrite(u32 reg, u32 val)
{
	write32(reg, val);
}
#endif

// Clears pending status interrupts and enables the ones for the end of a transfer and for errors
void DiResetStatus(void)
{
	DiRegWrite(DI_REG_SR, DISR_BRKINT | DISR_TCINT | DISR_DEINT | DISR_TCINTMASK | DISR_DEINTMASK);
}

void DiHardwareInit(DiState* state)
{
	DiResetStatus();
	DiRegWrite(DI_REG_CVR, DICVR_CVRINT);

	// Ensure DI is out of reset and spinup flag matches default
	state->SpinupEnabled = true;
	OSSetDiSpinup(true);
	if (OSIsDiResetAsserted())
		OSDeassertDiReset();
}

u32 DiReadCoverRegister(void)
{
	return read32(DI_REG_CVR);
}

u32 DiReadStatusRegister(void)
{
	return read32(DI_REG_SR);
}

void DiClearCoverInterrupt(void)
{
	u32 cvr = read32(DI_REG_CVR);
	DiRegWrite(DI_REG_CVR, (cvr & DICVR_CVRINTMASK) | DICVR_CVRINT);
}

void DiMaskCoverInterrupt(void)
{
	u32 cvr = read32(DI_REG_CVR);
	DiRegWrite(DI_REG_CVR, cvr & ~(DICVR_CVRINT | DICVR_CVRINTMASK));
}

void DiUnmaskCoverInterrupt(void)
{
	u32 cvr = read32(DI_REG_CVR);
	DiRegWrite(DI_REG_CVR, (cvr & ~DICVR_CVRINT) | DICVR_CVRINTMASK);
}

void DiResetDrive(DiState* state, bool spinup)
{
	const bool isCoverUnmasked = (read32(DI_REG_CVR) & DICVR_CVRINTMASK) != 0;

	state->SpinupEnabled = spinup;
	state->LastError = 0;

	// The cover interrupt is of no use while the drive is in reset
	DiMaskCoverInterrupt();
	OSSetDiSpinup(spinup);

	// Somebody else can have left the drive in reset, then it was long enough
	if (!OSIsDiResetAsserted())
	{
		OSAssertDiReset();
		const u32 start = OSGetTimerValue();
		while (OSGetTimerValue() - start < DI_RESET_TICKS)
			;
	}
	OSDeassertDiReset();

	DiResetStatus();
	if (isCoverUnmasked)
		DiUnmaskCoverInterrupt();
}

s32 DiWaitForTransfer(DiState* state)
{
	while (true)
	{
		u32 sr = read32(DI_REG_SR);
		if (sr & DISR_DEINT)
		{
			DiRegWrite(DI_REG_SR, DISR_DEINT | DISR_TCINT | DISR_TCINTMASK | DISR_DEINTMASK);
			return DI_RESULT_DRIVE_ERROR;
		}
		if (sr & DISR_TCINT)
		{
			DiRegWrite(DI_REG_SR, DISR_TCINT | DISR_TCINTMASK | DISR_DEINTMASK);
			return DI_RESULT_OK;
		}
		if (sr & DISR_BRKINT)
		{
			DiRegWrite(DI_REG_SR, DISR_BRKINT | DISR_TCINTMASK | DISR_DEINTMASK);
			return DI_RESULT_BREAK;
		}

		// Wait for DI hardware interrupt via dedicated IRQ queue
		void* msg = NULL;
		OSClearAndEnableDIInterrupt();
		s32 ret = OSReceiveMessage(state->IrqQueueId, &msg, 0);
		if (ret < 0)
			return DI_RESULT_TIMEOUT;
	}
}

s32 DiExecuteImmediate(DiState* state, u32 cmd0, u32 cmd1, u32 cmd2, u32* immOut)
{
	DiRegWrite(DI_REG_SR, DISR_TCINT | DISR_DEINT | DISR_BRKINT | DISR_TCINTMASK | DISR_DEINTMASK);
	DiRegWrite(DI_REG_CMDBUF0, cmd0);
	DiRegWrite(DI_REG_CMDBUF1, cmd1);
	DiRegWrite(DI_REG_CMDBUF2, cmd2);
	DiRegWrite(DI_REG_LENGTH, 0);
	DiRegWrite(DI_REG_CR, DICR_TSTART);

	s32 res = DiWaitForTransfer(state);
	if (res == DI_RESULT_OK && immOut != NULL)
		*immOut = read32(DI_REG_IMMBUF);

	return res;
}

s32 DiExecuteDmaRead(DiState* state, u32 cmd0, u32 cmd1, u32 cmd2, void* dst, u32 length)
{
	if (dst == NULL || length == 0 || ((u32)dst & 0x1FU) != 0 || (length & 0x1FU) != 0)
		return DI_RESULT_INVALID;

	OSDCInvalidateRange(dst, length);
	OSAhbFlushTo(AHB_DI);

	u32 physAddr = OSVirtualToPhysical((u32)dst);
	DiRegWrite(DI_REG_SR, DISR_TCINT | DISR_DEINT | DISR_BRKINT | DISR_TCINTMASK | DISR_DEINTMASK);
	DiRegWrite(DI_REG_CMDBUF0, cmd0);
	DiRegWrite(DI_REG_CMDBUF1, cmd1);
	DiRegWrite(DI_REG_CMDBUF2, cmd2);
	DiRegWrite(DI_REG_MAR, physAddr);
	DiRegWrite(DI_REG_LENGTH, length);
	DiRegWrite(DI_REG_CR, DICR_DMA | DICR_TSTART);

	s32 res = DiWaitForTransfer(state);
	OSAhbFlushFrom(AHB_DI);
	OSDCInvalidateRange(dst, length);
	return res;
}
