/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_ohci - the usb controller of /dev/usb/oh1

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "oh1/usb_device.h"

#define CONTROLLER_MAX_PORTS     4
#define CONTROLLER_POWER_ON_TIME 5 // in units of 2 ms

// the content of the registers after a reset of the console
void ControllerStart(u8 portCount);
// One frame is a millisecond. The driver can do something between the start and the transfers
void ControllerStartFrame(void);
void ControllerRunTransfers(void);
u32 ControllerGetFrame(void);
bool ControllerHasInterrupt(void);

// like putting a device in, and pulling it out
void ControllerConnect(u8 port, UsbDevice* device);
void ControllerDisconnect(u8 port);
u32 ControllerGetPortStatus(u8 port);
void ControllerSetPortChange(u8 port, u32 change);
// The registers without their special behaviour
void ControllerSetRevision(u32 revision);
void ControllerSetControl(u32 control);
// How long the ports need before they have power. This stays the same for the next start
void ControllerSetPowerOnTime(u8 time);
