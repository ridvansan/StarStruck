#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# USBETH - Wii USB LAN Adapter ASIX AX88772 (/dev/net/usbeth/top, PID 0x08)
# Domain 8 is shared MEM1/MEM2, so MMUDOMAIN uses 0x0F.
#---------------------------------------------------------------------------------
SOURCES			:= source $(wildcard source/*/)
INCLUDES		:= source
DATA			:=
PROCESSID		:= 0x08
MMUDOMAIN		:= 0x0F
PRIORITY		:= 0x4A
VIRTUALADDR		:= 0x20C00000
PHYSADDR		:= 0x13BA0000
STACKSIZE		:= 0x1000

include $(SDKDIR)/modules.mk
