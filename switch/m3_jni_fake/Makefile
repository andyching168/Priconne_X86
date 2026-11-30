# SPDX-License-Identifier: MIT
# Build inside switch/docker's image (see switch/build.sh).
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: build with switch/build.sh)
endif

.DEFAULT_GOAL := all
TARGET      := m3_jni_fake
BUILD       := build
APP_TITLE   := M3 jni_fake no_std
APP_AUTHOR  := Priconne_X86
APP_VERSION := 0.1.0

PREFIX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC     := $(PREFIX)gcc
TOOLS  := $(DEVKITPRO)/tools/bin

ARCH    := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS  := -g -O2 -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fdata-sections $(ARCH) \
           -D__SWITCH__ -I$(DEVKITPRO)/libnx/include -I$(DEVKITPRO)/portlibs/switch/include \
           -Isource -I../bionic -I../jni_fake_nx -I$(BUILD)
LDFLAGS := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS    := -L$(DEVKITPRO)/portlibs/switch/lib -lz -L$(DEVKITPRO)/libnx/lib -lnx -lm

include ../jni_fake_nx/jni_fake_nx.mk
CFLAGS += $(JNI_FAKE_NX_CFLAGS)
LIBS   := $(JNI_FAKE_NX_LIBS) $(LIBS)

# Android AArch64 guest library (16 KiB pages, GNU hash, BIND_NOW)
GUEST_CC     := clang
GUEST_CFLAGS := --target=aarch64-linux-android29 -ffreestanding -O2 -fPIC -fstack-protector-strong \
                -fvisibility=hidden -nostdlib -shared -fuse-ld=lld -Wall -Wextra -Werror \
                -I../jni_fake_nx -Wl,-z,max-page-size=16384 -Wl,--hash-style=gnu -Wl,-z,now \
                -Wl,-soname,libjni_guest.so

BIONIC := so_loader.c bionic_tls.c b_errno.c b_thread.c b_stdio.c b_fs.c b_time.c b_mem.c b_dl.c b_misc.c b_net.c b_table.c b_prof.c
OBJS   := $(BUILD)/main.o $(BIONIC:%.c=$(BUILD)/bionic_%.o) $(BUILD)/libjni_guest_so.o $(JNI_FAKE_NX_OBJS)

.PHONY: all clean
all: $(TARGET).nro

$(BUILD):
	mkdir -p $@

$(BUILD)/libjni_guest.so: guest/jni_guest.c ../jni_fake_nx/jni_abi.h | $(BUILD)
	$(GUEST_CC) $(GUEST_CFLAGS) -o $@ $<
	@llvm-readelf -d $@ | grep -q GNU_HASH || (echo "libjni_guest.so has no GNU hash" && false)

$(BUILD)/libjni_guest_so.o $(BUILD)/libjni_guest_so.h: $(BUILD)/libjni_guest.so
	cd $(BUILD) && $(TOOLS)/bin2s -a 4096 -H libjni_guest_so.h libjni_guest.so > libjni_guest_so.s
	$(CC) -x assembler-with-cpp $(ARCH) -c $(BUILD)/libjni_guest_so.s -o $(BUILD)/libjni_guest_so.o

$(BUILD)/main.o: source/main.c ../jni_fake_nx/jni_abi.h $(BUILD)/libjni_guest_so.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/bionic_%.o: ../bionic/%.c ../bionic/*.h | $(BUILD)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS) $(JNI_FAKE_NX_LIBS)
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: | $(BUILD)
	$(TOOLS)/nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp
	$(TOOLS)/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp

clean:
	rm -rf $(BUILD) $(TARGET).nro
