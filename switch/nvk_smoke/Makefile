# SPDX-License-Identifier: MIT
# Build inside switch/docker's image (see switch/build.sh).
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: build with switch/build.sh)
endif

TARGET   := nvk_smoke
BUILD    := build
APP_TITLE   := NVK Smoke Test
APP_AUTHOR  := Priconne_X86
APP_VERSION := 0.1.0

PREFIX   := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC       := $(PREFIX)gcc
PKGCONF  := $(DEVKITPRO)/portlibs/switch/bin/aarch64-none-elf-pkg-config
TOOLS    := $(DEVKITPRO)/tools/bin
VK_HEADERS ?= /opt/vkheaders

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS   := -g -O2 -Wall -Wextra -Wno-unused-parameter $(ARCH) \
            -I$(DEVKITPRO)/libnx/include -I$(DEVKITPRO)/portlibs/switch/include -I$(VK_HEADERS) -I$(BUILD) \
            $(shell $(PKGCONF) --cflags nxvk)
LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS     := $(shell $(PKGCONF) --static --libs nxvk) -L$(DEVKITPRO)/libnx/lib -lnx -lstdc++ -lm -pthread

SHADERS  := rgb.comp expand.comp tri.vert tri.frag
SPV_OBJS := $(foreach s,$(SHADERS),$(BUILD)/$(subst .,_,$(s))_spv.o)
SPV_HDRS := $(foreach s,$(SHADERS),$(BUILD)/$(subst .,_,$(s))_spv.h)
OBJS     := $(BUILD)/main.o $(BUILD)/nvk_compat.o $(SPV_OBJS)

.PHONY: all clean
all: $(TARGET).nro

$(BUILD):
	mkdir -p $@

# shaders/x.y -> build/x.y.spv -> build/x_y_spv.{s,h,o} (symbols x_y_spv, x_y_spv_size)
$(BUILD)/%.spv: shaders/% | $(BUILD)
	glslangValidator -V --target-env vulkan1.3 -o $@ $<

define SPV_RULE
$(BUILD)/$(subst .,_,$(1))_spv.o $(BUILD)/$(subst .,_,$(1))_spv.h: $(BUILD)/$(1).spv
	cd $(BUILD) && $(TOOLS)/bin2s -a 4 -H $(subst .,_,$(1))_spv.h $(1).spv > $(subst .,_,$(1))_spv.s
	$(CC) -x assembler-with-cpp $(ARCH) -c $(BUILD)/$(subst .,_,$(1))_spv.s -o $(BUILD)/$(subst .,_,$(1))_spv.o
endef
$(foreach s,$(SHADERS),$(eval $(call SPV_RULE,$(s))))

$(BUILD)/main.o: source/main.c $(SPV_HDRS) | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/nvk_compat.o: source/nvk_compat.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: | $(BUILD)
	$(TOOLS)/nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp
	$(TOOLS)/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp

clean:
	rm -rf $(BUILD) $(TARGET).nro
