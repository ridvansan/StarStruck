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

TESTS := bigint ecdsa rsa iosc es_syscalls

RUNTIME := runtime/start.s runtime/test.c $(addprefix $(ROOT)/core/source/,string.c vsprintf.c ios/processor.c)
ECC     := $(CRYPTO)/bigint.c $(CRYPTO)/iosc_ecdsa.c $(CRYPTO)/iosc_sect233r1.c $(wildcard $(CURVE)/*.c)

bigint_SOURCES := crypto/bigint_test.c $(CRYPTO)/bigint.c
ecdsa_SOURCES  := crypto/ecdsa_test.c $(ECC)
rsa_SOURCES    := crypto/rsa_test.c $(CRYPTO)/bigint.c $(CRYPTO)/iosc_rsa.c $(CURVE)/bigint_convert.c
iosc_SOURCES   := crypto/iosc_test.c crypto/mock_console.c runtime/mock_kernel.c runtime/software_engines.c \
                  $(ECC) $(CRYPTO)/iosc.c $(CRYPTO)/keyring.c \
                  $(addprefix $(CRYPTO)/iosc_,aes.c certificate.c ecdh.c hash.c prng.c publickey.c rsa.c helpers_asm.s)

es_syscalls_SOURCES := kernel/es_syscalls_test.c runtime/mock_kernel.c \
                       $(addprefix $(KERNEL)/,memory/ahb.c messaging/resourceManager.c scheduler/threads.c)

TEST_CFLAGS := $(CFLAGS) -I $(ROOT)/core/include -iquote $(KERNEL) -iquote . -I $(BUILD) -Werror
HEADERS     := $(wildcard runtime/*.h) $(shell find $(KERNEL) $(ROOT)/core/include -name '*.h')

.PHONY: all clean $(TESTS)

all: $(TESTS)

$(TESTS): %: $(BUILD)/%.elf $(BUILD)/armsim
	@$(BUILD)/armsim $<

$(BUILD):
	@mkdir -p $@

$(BUILD)/armsim: armsim/armsim.c | $(BUILD)
	$(HOSTCC) -std=gnu11 -O2 -Wall -Wextra -Werror $< -o $@

$(BUILD)/%_vectors.h: crypto/generate_vectors.py crypto/reference.py | $(BUILD)
	PYTHONDONTWRITEBYTECODE=1 $(PYTHON) $< $* $@

$(BUILD)/bigint.elf: $(BUILD)/bigint_vectors.h
$(BUILD)/ecdsa.elf: $(BUILD)/ecdsa_vectors.h
$(BUILD)/rsa.elf: $(BUILD)/rsa_vectors.h
$(BUILD)/iosc.elf: $(BUILD)/iosc_vectors.h

.SECONDEXPANSION:
$(BUILD)/%.elf: $$($$*_SOURCES) $(RUNTIME) runtime/test.ld $(HEADERS) | $(BUILD)
	$(CC) $(TEST_CFLAGS) -nostdlib -Wl,--gc-sections,--no-warn-rwx-segments -T runtime/test.ld \
		$(filter %.c,$($*_SOURCES) $(RUNTIME)) -x assembler-with-cpp $(filter %.s,$($*_SOURCES) $(RUNTIME)) -x none -lgcc -o $@

clean:
	rm -rf $(BUILD)
