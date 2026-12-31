#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# SO - Network Socket Manager (/dev/net/ip/top, PID 0x09)
#---------------------------------------------------------------------------------
SOURCES			:= source $(wildcard source/*/)
INCLUDES		:= source
DATA			:=
PROCESSID		:= 0x09
MMUDOMAIN		:= 0x09
PRIORITY		:= 0x48
VIRTUALADDR		:= 0x20800000
PHYSADDR		:= 0x13B00000
STACKSIZE		:= 0x1000

include $(SDKDIR)/modules.mk
