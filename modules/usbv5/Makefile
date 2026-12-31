#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# USBV5 - IOS58 USB v5 Frontend (/dev/usb/ven & /dev/usb/hid, PID 0x11)
# PID 0x11 >= 16, so MMUDOMAIN uses domain 0x0F (valid 4-bit ARMv5 domain).
#---------------------------------------------------------------------------------
SOURCES			:= source $(wildcard source/*/)
INCLUDES		:= source
DATA			:=
PROCESSID		:= 0x11
MMUDOMAIN		:= 0x0F
PRIORITY		:= 0x56
VIRTUALADDR		:= 0x20700000
PHYSADDR		:= 0x13AE0000
STACKSIZE		:= 0x1000

include $(SDKDIR)/modules.mk
