#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# NCD - Network Configuration Device (/dev/net/ncd/manage, PID 0x0D)
#---------------------------------------------------------------------------------
SOURCES			:= source $(wildcard source/*/)
INCLUDES		:= source
DATA			:=
PROCESSID		:= 0x0D
PRIORITY		:= 0x48
VIRTUALADDR		:= 0x20500000
PHYSADDR		:= 0x138D8000
STACKSIZE		:= 0x1000

include $(SDKDIR)/modules.mk
