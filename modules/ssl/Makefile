#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# SSL - TLS/SSL Resource Manager (/dev/net/ssl, PID 0x10)
# PID 0x10 >= 16, so MMUDOMAIN uses domain 0x0F (valid 4-bit ARMv5 domain).
#---------------------------------------------------------------------------------
SOURCES			:= source $(wildcard source/*/)
INCLUDES		:= source
DATA			:=
PROCESSID		:= 0x10
MMUDOMAIN		:= 0x0F
PRIORITY		:= 0x48
VIRTUALADDR		:= 0x20900000
PHYSADDR		:= 0x13B40000
STACKSIZE		:= 0x2000

include $(SDKDIR)/modules.mk
