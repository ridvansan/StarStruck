#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# EHCI - USB 2.0 Host Controller (/dev/usb/ehc, PID 0x06)
#---------------------------------------------------------------------------------
SOURCES			:= source $(wildcard source/*/)
INCLUDES		:= source
DATA			:=
PROCESSID		:= 0x06
PRIORITY		:= 0x58
VIRTUALADDR		:= 0x138D0000
PHYSADDR		:= 0x138D0000
STACKSIZE		:= 0x1000

include $(SDKDIR)/modules.mk
