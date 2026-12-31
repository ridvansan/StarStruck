#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# KD - WiiConnect24 (/dev/net/kd/request, /dev/net/kd/time, PID 0x0C)
#---------------------------------------------------------------------------------
SOURCES			:= source $(wildcard source/*/)
INCLUDES		:= source
DATA			:=
PROCESSID		:= 0x0C
PRIORITY		:= 0x48
VIRTUALADDR		:= 0x20600000
PHYSADDR		:= 0x138E4000
STACKSIZE		:= 0x1000

include $(SDKDIR)/modules.mk
