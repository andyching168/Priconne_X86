# SPDX-License-Identifier: MIT
# Build inside switch/docker's image (see switch/build.sh).
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: build with switch/build.sh)
endif

TARGET   := m1_loader
BUILD    := build
APP_TITLE   := M1 Native Loader Test
APP_AUTHOR  := Priconne_X86
APP_VERSION := 0.1.0

PREFIX   := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC       := $(PREFIX)gcc
TOOLS    := $(DEVKITPRO)/tools/bin

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS   := -g -O2 -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fdata-sections $(ARCH) \
            -D__SWITCH__ -I$(DEVKITPRO)/libnx/include -I$(DEVKITPRO)/portlibs/switch/include -Isource -I../bionic \
            -I$(BUILD)
LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS     := -L$(DEVKITPRO)/portlibs/switch/lib -lz -L$(DEVKITPRO)/libnx/lib -lnx -lm

# the guest: an Android AArch64 library, as the NDK's clang would make it (16 KiB pages, GNU hash, BIND_NOW)
GUEST_CC     := clang
GUEST_CFLAGS := --target=aarch64-linux-android29 -ffreestanding -O2 -fPIC -fstack-protector-strong -fvisibility=hidden \
                -nostdlib -shared -fuse-ld=lld -Wl,-z,max-page-size=16384 -Wl,--hash-style=gnu -Wl,-z,now \
                -Wl,-soname,libguest.so

SRCS     := main.c host_shims.c
# the native bionic layer and the loader, shared with the game's runner
BIONIC   := so_loader.c bionic_tls.c b_errno.c b_thread.c b_stdio.c b_fs.c b_time.c b_mem.c b_dl.c b_misc.c b_net.c b_table.c b_prof.c
OBJS     := $(SRCS:%.c=$(BUILD)/%.o) $(BIONIC:%.c=$(BUILD)/bionic_%.o) $(BUILD)/libguest_so.o

.PHONY: all clean
all: $(TARGET).nro

$(BUILD):
	mkdir -p $@

$(BUILD)/libguest.so: guest/guest_test.c | $(BUILD)
	$(GUEST_CC) $(GUEST_CFLAGS) -o $@ $<
	@llvm-readelf -d $@ | grep -q GNU_HASH || (echo "libguest.so has no GNU hash" && false)
	@llvm-objdump -d $@ | grep -qi tpidr_el0 || (echo "libguest.so does not read TPIDR_EL0 for its canary" && false)

$(BUILD)/libguest_so.o $(BUILD)/libguest_so.h: $(BUILD)/libguest.so
	cd $(BUILD) && $(TOOLS)/bin2s -a 4096 -H libguest_so.h libguest.so > libguest_so.s
	$(CC) -x assembler-with-cpp $(ARCH) -c $(BUILD)/libguest_so.s -o $(BUILD)/libguest_so.o

$(BUILD)/main.o: source/main.c $(BUILD)/libguest_so.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: source/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/bionic_%.o: ../bionic/%.c ../bionic/*.h | $(BUILD)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: | $(BUILD)
	$(TOOLS)/nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp
	$(TOOLS)/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp

clean:
	rm -rf $(BUILD) $(TARGET).nro
