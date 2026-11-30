# SPDX-License-Identifier: GPL-3.0-or-later
# Build inside switch/docker's image (see switch/build.sh).
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: build with switch/build.sh)
endif

TARGET   := m2_vkhost_smoke
BUILD    := build
APP_TITLE   := M2b Vulkan Host Smoke
APP_AUTHOR  := Priconne_X86
APP_VERSION := 0.1.0

PREFIX   := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC       := $(PREFIX)gcc
PKGCONF  := $(DEVKITPRO)/portlibs/switch/bin/aarch64-none-elf-pkg-config
TOOLS    := $(DEVKITPRO)/tools/bin
VK_HEADERS ?= /opt/vkheaders
VKDIR    := ../gles_nx/vk
SNX      := ../third_party/scarletnx/src

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS   := -g -O2 -Wall -Wextra -Wno-unused-parameter $(ARCH) \
            -I../gles_nx/include -I$(SNX) \
            -I$(DEVKITPRO)/libnx/include -I$(DEVKITPRO)/portlibs/switch/include -I$(VK_HEADERS) \
            $(shell $(PKGCONF) --cflags nxvk)
LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS     := $(shell $(PKGCONF) --static --libs nxvk) -L$(DEVKITPRO)/libnx/lib -lnx -lstdc++ -lm -pthread

OBJS     := $(BUILD)/main.o $(BUILD)/vk_host_nx.o $(BUILD)/nvk_compat.o

.PHONY: all clean
all: $(TARGET).nro

$(BUILD):
	mkdir -p $@

$(BUILD)/main.o: source/main.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: $(VKDIR)/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: | $(BUILD)
	$(TOOLS)/nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp
	$(TOOLS)/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp

clean:
	rm -rf $(BUILD) $(TARGET).nro
