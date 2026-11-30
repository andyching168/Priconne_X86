# SPDX-License-Identifier: GPL-3.0-or-later
# link_test.nro: everything of M2's GLES/EGL side compiled and linked under devkitA64 (build with switch/build.sh gles_nx/port)
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: build with switch/build.sh)
endif

TARGET   := link_test
BUILD    := build
APP_TITLE   := GLES NX Link Test
APP_AUTHOR  := Priconne_X86
APP_VERSION := 0.1.0

PREFIX   := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC       := $(PREFIX)gcc
PKGCONF  := $(DEVKITPRO)/portlibs/switch/bin/aarch64-none-elf-pkg-config
TOOLS    := $(DEVKITPRO)/tools/bin

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS   := -g -O2 -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fdata-sections $(ARCH) \
            -D__SWITCH__ -I$(DEVKITPRO)/libnx/include -I$(DEVKITPRO)/portlibs/switch/include -I../../bionic -I$(BUILD)
LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(BUILD)/$(TARGET).map

.DEFAULT_GOAL := all
include gles_nx.mk

OBJS     := $(BUILD)/link_test.o $(GLES_NX_OBJS)
LIBS     := $(GLES_NX_LIBS)

.PHONY: all clean
all: $(TARGET).nro

$(BUILD)/link_test.o: link_test.c $(GLES_NX_GENERATED)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(GLES_NX_CFLAGS) -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp:
	@mkdir -p $(@D)
	$(TOOLS)/nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp
	$(TOOLS)/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp

clean:
	rm -rf $(BUILD) $(TARGET).nro
