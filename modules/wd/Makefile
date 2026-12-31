#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# WD - Wireless Driver Management (/dev/net/wd/command, PID 0x0A)
# Domain 0x0A is reserved for unmapped HW guard pages, so MMUDOMAIN uses 0x0F.
#---------------------------------------------------------------------------------
SOURCES			:= source $(wildcard source/*/)
INCLUDES		:= source
DATA			:=
PROCESSID		:= 0x0A
MMUDOMAIN		:= 0x0F
PRIORITY		:= 0x4A
VIRTUALADDR		:= 0x20B00000
PHYSADDR		:= 0x13B80000
STACKSIZE		:= 0x1000

include $(SDKDIR)/modules.mk
