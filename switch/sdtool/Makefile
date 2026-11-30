# SPDX-License-Identifier: MIT
# Build inside switch/docker's image (see switch/build.sh).
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: build with switch/build.sh)
endif

TARGET   := sdtool
BUILD    := build
APP_TITLE   := sdtool
APP_AUTHOR  := Priconne_X86
APP_VERSION := 0.1.0

PREFIX   := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC       := $(PREFIX)gcc
TOOLS    := $(DEVKITPRO)/tools/bin

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS   := -g -O2 -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fdata-sections $(ARCH) \
            -D__SWITCH__ -I$(DEVKITPRO)/libnx/include -I$(DEVKITPRO)/portlibs/switch/include -Isource -I$(BUILD)
LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS     := -L$(DEVKITPRO)/libnx/lib -lnx -lm

SRCS     := main.c
OBJS     := $(SRCS:%.c=$(BUILD)/%.o)

.PHONY: all clean
all: $(TARGET).nro

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: source/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: | $(BUILD)
	$(TOOLS)/nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp
	$(TOOLS)/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp

clean:
	rm -rf $(BUILD) $(TARGET).nro
