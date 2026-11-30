# SPDX-License-Identifier: MIT
# Build inside switch/docker's image (see switch/build.sh).
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: build with switch/build.sh)
endif

TARGET   := m2_adapter_test
BUILD    := build
APP_TITLE   := M2 Adapter Test
APP_AUTHOR  := Priconne_X86
APP_VERSION := 0.1.0

PREFIX   := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC       := $(PREFIX)gcc
TOOLS    := $(DEVKITPRO)/tools/bin

ADAPTER  := ../gles_nx/adapter
SCARLET  := ../third_party/scarletnx/src
ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS   := -std=gnu2x -g -O2 -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fdata-sections $(ARCH) \
            -D__SWITCH__ -I$(DEVKITPRO)/libnx/include -I$(DEVKITPRO)/portlibs/switch/include -Isource -I$(ADAPTER) -I$(SCARLET) \
            -I$(BUILD)
LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS     := -L$(DEVKITPRO)/portlibs/switch/lib -L$(DEVKITPRO)/libnx/lib -lnx -lm

SRCS     := main.c
OBJS     := $(SRCS:%.c=$(BUILD)/%.o) $(BUILD)/hle_adapter_c.o $(BUILD)/hle_adapter_S.o $(BUILD)/callee_test_S.o

.PHONY: all clean
all: $(TARGET).nro

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: source/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/hle_adapter_c.o: $(ADAPTER)/hle_adapter.c $(ADAPTER)/hle_adapter.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/hle_adapter_S.o: $(ADAPTER)/hle_adapter.S | $(BUILD)
	$(CC) -x assembler-with-cpp $(ARCH) -c $< -o $@

$(BUILD)/callee_test_S.o: source/callee_test.S | $(BUILD)
	$(CC) -x assembler-with-cpp $(ARCH) -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: | $(BUILD)
	$(TOOLS)/nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp
	$(TOOLS)/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp

clean:
	rm -rf $(BUILD) $(TARGET).nro
