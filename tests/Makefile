# Tests of the code that does not need the hardware. Every test is compiled for Starlet with the flags of the kernel
# and runs on the build machine in armsim, see armsim/armsim.c.
#
#   make            build and run all tests
#   make bigint     build and run one test

export SDKDIR ?= $(CURDIR)/../sdk
include $(SDKDIR)/starstruck_rules

HOSTCC ?= gcc
PYTHON ?= python3

ROOT   := ..
BUILD  := build
KERNEL := $(ROOT)/kernel/source
CRYPTO := $(KERNEL)/crypto
CURVE  := $(CRYPTO)/ellipticCurve
ES     := $(ROOT)/modules/es/source
OH1    := $(ROOT)/modules/oh1/source
STM    := $(ROOT)/modules/stm/source
DI     := $(ROOT)/modules/di/source
SDI    := $(ROOT)/modules/sdi/source
NCD    := $(ROOT)/modules/ncd/source
KD     := $(ROOT)/modules/kd/source
EHCI   := $(ROOT)/modules/ehci/source
USBV5  := $(ROOT)/modules/usbv5/source
SO     := $(ROOT)/modules/so/source
SSL    := $(ROOT)/modules/ssl/source
WL     := $(ROOT)/modules/wl/source
WD     := $(ROOT)/modules/wd/source
USBETH := $(ROOT)/modules/usbeth/source

TESTS := bigint ecdsa rsa sha iosc hardware irq es_syscalls launch_module es oh0 oh1 ehci usbv5 stm di sdi ncd kd so ssl wl wd usbeth integration

RUNTIME := runtime/start.s runtime/test.c $(addprefix $(ROOT)/core/source/,string.c vsprintf.c ios/processor.c)
ECC     := $(CRYPTO)/bigint.c $(CRYPTO)/iosc_ecdsa.c $(CRYPTO)/iosc_sect233r1.c $(wildcard $(CURVE)/*.c)
IOSC    := crypto/mock_console.c runtime/mock_kernel.c runtime/software_engines.c \
           $(ECC) $(CRYPTO)/iosc.c $(CRYPTO)/keyring.c \
           $(addprefix $(CRYPTO)/iosc_,aes.c certificate.c ecdh.c hash.c prng.c publickey.c rsa.c helpers_asm.s)

bigint_SOURCES := crypto/bigint_test.c $(CRYPTO)/bigint.c
ecdsa_SOURCES  := crypto/ecdsa_test.c $(ECC)
rsa_SOURCES    := crypto/rsa_test.c $(CRYPTO)/bigint.c $(CRYPTO)/iosc_rsa.c $(CURVE)/bigint_convert.c
iosc_SOURCES   := crypto/iosc_test.c $(IOSC)
sha_SOURCES    := crypto/sha_test.c runtime/software_engines.c runtime/test_heap.c runtime/switch_stack.s \
                  $(addprefix $(CRYPTO)/,sha.c hmac.c iosc_hash.c keyring.c)

# memory.c has the same functions as the mocks, the first ones are used
hardware_SOURCES := kernel/hardware_test.c runtime/mock_kernel.c \
                    $(addprefix $(KERNEL)/,core/gpio.c memory/memory.c peripherals/discInterface.c utils/utils.c)
hardware_CFLAGS  := -Wl,--allow-multiple-definition

irq_SOURCES := kernel/irq_test.c runtime/mock_kernel.c $(KERNEL)/interrupt/irq.c

es_syscalls_SOURCES := kernel/es_syscalls_test.c runtime/mock_kernel.c \
                       $(addprefix $(KERNEL)/,memory/ahb.c messaging/resourceManager.c scheduler/threads.c)

launch_module_SOURCES := kernel/launch_module_test.c runtime/mock_kernel.c $(KERNEL)/scheduler/threads.c

# es.c is part of es/es_module.c
es_SOURCES := $(wildcard es/*.c) runtime/switch_stack.s runtime/test_heap.c $(IOSC) $(ROOT)/core/source/fs/fs.c $(ROOT)/core/source/types.c \
              $(filter-out $(ES)/es.c,$(shell find $(ES) -name '*.c'))
es_PARTS   := device titles power tickets contents keys launch memory
es_CFLAGS  := -iquote $(ES) -Wl,--wrap=RootKeyModulus,--wrap=RSA_VerifyHash

# oh1.c is part of oh1/oh1_module.c
oh1_SOURCES := $(wildcard oh1/*.c) runtime/switch_stack.s runtime/test_heap.c $(ROOT)/core/source/ios/printk.c \
               $(filter-out $(OH1)/oh1.c,$(wildcard $(OH1)/*.c))
oh1_PARTS   := start transfers ports hotplug devices descriptors memory interruptions
oh1_CFLAGS  := -iquote $(OH1)

# oh0 shares the OHCI driver configured for OHCI0 (0x0D050000, IRQ_OHCI0, /dev/usb/oh0, 0x13870000)
oh0_SOURCES := $(oh1_SOURCES)
oh0_PARTS   := start transfers ports hotplug
oh0_CFLAGS  := -iquote $(OH1) -DOHCI_TEST_OH0 -DOHCI_REG_BASE='((void*)0x0d050000)' -DOHCI_IRQ=IRQ_OHCI0 \
               -DOHCI_HCCA_BASE='((void*)0x13870000)' -DOHCI_TRANSFER_BASE='((void*)0x13870400)' \
               -DOHCI_HEAP_BASE='((void*)0x13871400)' -DOHCI_MODULE_NAME='"OH0"'

stm_SOURCES := stm/stm_test.c $(STM)/stm.c $(STM)/hardware.c $(ROOT)/core/source/ios/printk.c
stm_CFLAGS  := -iquote $(STM) -DSTM_TEST_BUILD

di_SOURCES := di/di_test.c $(DI)/di.c $(DI)/hardware.c $(ROOT)/core/source/ios/printk.c
di_CFLAGS  := -iquote $(DI) -DDI_TEST_BUILD

sdi_SOURCES := sdi/sdi_test.c $(SDI)/sdi.c $(SDI)/hardware.c $(ROOT)/core/source/ios/printk.c
sdi_CFLAGS  := -iquote $(SDI) -DSDI_TEST_BUILD

ncd_SOURCES := ncd/ncd_test.c $(NCD)/ncd.c $(ROOT)/core/source/ios/printk.c
ncd_CFLAGS  := -iquote $(NCD) -DNCD_TEST_BUILD

kd_SOURCES  := kd/kd_test.c $(KD)/kd.c $(ROOT)/core/source/ios/printk.c
kd_CFLAGS   := -iquote $(KD) -DKD_TEST_BUILD

ehci_SOURCES := ehci/ehci_test.c $(EHCI)/ehci.c $(EHCI)/hardware.c $(ROOT)/core/source/ios/printk.c
ehci_CFLAGS  := -iquote $(EHCI) -DEHCI_TEST_BUILD

usbv5_SOURCES := usbv5/usbv5_test.c $(USBV5)/usbv5.c $(ROOT)/core/source/ios/printk.c
usbv5_CFLAGS  := -iquote $(USBV5) -DUSBV5_TEST_BUILD

so_SOURCES := so/so_test.c $(SO)/so.c $(ROOT)/core/source/ios/printk.c
so_CFLAGS  := -iquote $(SO) -DSO_TEST_BUILD

ssl_SOURCES := ssl/ssl_test.c $(SSL)/ssl.c $(ROOT)/core/source/ios/printk.c
ssl_CFLAGS  := -iquote $(SSL) -DSSL_TEST_BUILD

wl_SOURCES := wl/wl_test.c $(WL)/wl.c $(WL)/hardware.c $(ROOT)/core/source/ios/printk.c
wl_CFLAGS  := -iquote $(WL) -DWL_TEST_BUILD

wd_SOURCES := wd/wd_test.c $(WD)/wd.c $(ROOT)/core/source/ios/printk.c
wd_CFLAGS  := -iquote $(WD) -DWD_TEST_BUILD

usbeth_SOURCES := usbeth/usbeth_test.c $(USBETH)/usbeth.c $(ROOT)/core/source/ios/printk.c
usbeth_CFLAGS  := -iquote $(USBETH) -DUSBETH_TEST_BUILD

integration_SOURCES := integration/integration_test.c $(SO)/so.c $(SSL)/ssl.c $(EHCI)/ehci.c $(EHCI)/hardware.c \
                       $(USBV5)/usbv5.c $(WL)/wl.c $(WL)/hardware.c $(WD)/wd.c $(ROOT)/core/source/ios/printk.c
integration_CFLAGS  := -iquote $(SO) -iquote $(SSL) -iquote $(EHCI) -iquote $(USBV5) -iquote $(WL) -iquote $(WD) \
                       -DSO_TEST_BUILD -DSSL_TEST_BUILD -DEHCI_TEST_BUILD -DUSBV5_TEST_BUILD -DWL_TEST_BUILD -DWD_TEST_BUILD

TEST_CFLAGS := $(CFLAGS) -I $(ROOT)/core/include -iquote $(KERNEL) -iquote . -I $(BUILD) -Werror
HEADERS     := $(wildcard runtime/*.h) $(shell find es oh1 stm di sdi ncd kd ehci usbv5 so ssl wl wd usbeth integration $(ES) $(OH1) $(STM) $(DI) $(SDI) $(NCD) $(KD) $(EHCI) $(USBV5) $(SO) $(SSL) $(WL) $(WD) $(USBETH) $(KERNEL) $(ROOT)/core/include -name '*.h')

# These are split into parts, so that make -j can run them at the same time
ES_TESTS  := $(addprefix es_,$(es_PARTS))
OH0_TESTS := $(addprefix oh0_,$(oh0_PARTS))
OH1_TESTS := $(addprefix oh1_,$(oh1_PARTS))

.PHONY: all clean $(TESTS) $(ES_TESTS) $(OH0_TESTS) $(OH1_TESTS)

all: $(TESTS)

$(filter-out es oh0 oh1,$(TESTS)): %: $(BUILD)/%.elf $(BUILD)/armsim
	@$(BUILD)/armsim $<

es: $(ES_TESTS)
oh0: $(OH0_TESTS)
oh1: $(OH1_TESTS)

$(ES_TESTS): es_%: $(BUILD)/es.elf $(BUILD)/armsim
	@$(BUILD)/armsim $< $*

$(OH0_TESTS): oh0_%: $(BUILD)/oh0.elf $(BUILD)/armsim
	@$(BUILD)/armsim $< $*

$(OH1_TESTS): oh1_%: $(BUILD)/oh1.elf $(BUILD)/armsim
	@$(BUILD)/armsim $< $*

$(BUILD):
	@mkdir -p $@

$(BUILD)/armsim: armsim/armsim.c | $(BUILD)
	$(HOSTCC) -std=gnu11 -O2 -Wall -Wextra -Werror $< -o $@

$(BUILD)/%_vectors.h: crypto/generate_vectors.py crypto/reference.py crypto/vector_tools.py | $(BUILD)
	PYTHONDONTWRITEBYTECODE=1 $(PYTHON) $< $* $@

$(BUILD)/es_vectors.h: es/generate_vectors.py crypto/reference.py crypto/vector_tools.py | $(BUILD)
	PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=crypto $(PYTHON) $< $@

$(BUILD)/bigint.elf: $(BUILD)/bigint_vectors.h
$(BUILD)/ecdsa.elf: $(BUILD)/ecdsa_vectors.h
$(BUILD)/rsa.elf: $(BUILD)/rsa_vectors.h
$(BUILD)/iosc.elf: $(BUILD)/iosc_vectors.h
$(BUILD)/es.elf: $(BUILD)/es_vectors.h

.SECONDEXPANSION:
$(BUILD)/%.elf: $$($$*_SOURCES) $(RUNTIME) runtime/test.ld $(HEADERS) | $(BUILD)
	$(CC) $(TEST_CFLAGS) $($*_CFLAGS) -nostdlib -Wl,--gc-sections,--no-warn-rwx-segments -T runtime/test.ld \
		$(filter %.c,$($*_SOURCES) $(RUNTIME)) -x assembler-with-cpp $(filter %.s,$($*_SOURCES) $(RUNTIME)) -x none -lgcc -o $@

clean:
	rm -rf $(BUILD)
