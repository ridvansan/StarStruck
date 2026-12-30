/*
	starstruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	iosc_sect233r1 - the domain parameters of the elliptic curve used by iosc

	Copyright (C) 2021	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "ellipticCurve/curvePoint.h"

// the sect233r1 curve y^2 + xy = x^3 + x^2 + b and its generator, filled in by InitSect233r1Parameters
extern CurveParameters CurveSect233r1;
extern CurvePoint GeneratorSect233r1;

void InitSect233r1Parameters(void);
