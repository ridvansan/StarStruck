#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------
ifeq ($(SDKDIR),)
export SDKDIR = $(CURDIR)/../../sdk
endif

include $(SDKDIR)/starstruck_rules

#---------------------------------------------------------------------------------
# OH0 - External USB 1.1 OHCI host controller (/dev/usb/oh0, PID 0x04)
# Shares the OHCI driver core with modules/oh1, configured for OHCI0 hardware
# registers (0x0D050000), IRQ_OHCI0, and its own uncached DMA region at 0x13870000.
#---------------------------------------------------------------------------------
SOURCES			:= ../oh1/source
INCLUDES		:= ../oh1/source
DATA			:=
PROCESSID		:= 0x04
PRIORITY		:= 0x58
VIRTUALADDR		:= 0x138C0000
PHYSADDR		:= 0x138C0000
STACKSIZE		:= 0x800

CFLAGS			+= -DOHCI_REG_BASE='((void*)0x0d050000)' \
				   -DOHCI_IRQ=IRQ_OHCI0 \
				   -DOHCI_HCCA_BASE='((void*)0x13870000)' \
				   -DOHCI_TRANSFER_BASE='((void*)0x13870400)' \
				   -DOHCI_HEAP_BASE='((void*)0x13871400)' \
				   -DOHCI_MODULE_NAME='"OH0"'

include $(SDKDIR)/modules.mk
