/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	test_devices - the usb devices of the tests of OH1

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "oh1/usb_device.h"

#ifdef OHCI_TEST_OH0
#define OHCI_TEST_PREFIX   "/dev/usb/oh0"
#else
#define OHCI_TEST_PREFIX   "/dev/usb/oh1"
#endif

// endpoints of the bluetooth module of the Wii
#define BLUETOOTH_EVENTS   0x81
#define BLUETOOTH_DATA_IN  0x82
#define BLUETOOTH_DATA_OUT 0x02
#define BLUETOOTH_PATH     OHCI_TEST_PREFIX "/57e/305"

#define KEYBOARD_KEYS      0x81
#define KEYBOARD_PATH      OHCI_TEST_PREFIX "/46d/c31c"

extern const UsbDeviceType BluetoothType;
extern const UsbDeviceType KeyboardType; // low speed
