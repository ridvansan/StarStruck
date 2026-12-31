#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# WL - Broadcom BCM4318 SDIO1 Wi-Fi Driver (/dev/wl0, PID 0x0B)
#---------------------------------------------------------------------------------
SOURCES			:= source $(wildcard source/*/)
INCLUDES		:= source
DATA			:=
PROCESSID		:= 0x0B
MMUDOMAIN		:= 0x0B
PRIORITY		:= 0x52
VIRTUALADDR		:= 0x20A00000
PHYSADDR		:= 0x13B60000
STACKSIZE		:= 0x1000

include $(SDKDIR)/modules.mk
