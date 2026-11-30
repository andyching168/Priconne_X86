# SPDX-License-Identifier: MIT
# M4: Boot Unity 6 (Priconne TW v6.0.1) natively on Nintendo Switch.
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: build with switch/build.sh)
endif

.DEFAULT_GOAL := all
TARGET      := m4_unity
BUILD       := build
APP_TITLE   := Priconne M4 Unity
APP_AUTHOR  := Priconne_X86
APP_VERSION := 0.1.0

PREFIX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC     := $(PREFIX)gcc
TOOLS  := $(DEVKITPRO)/tools/bin

ARCH    := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS  := -g -O2 -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fdata-sections $(ARCH) \
           -D__SWITCH__ -I$(DEVKITPRO)/libnx/include -I$(DEVKITPRO)/portlibs/switch/include \
           -Isource -I../bionic -I../gles_nx -I../jni_fake_nx -I../libandroid_nx -I$(BUILD)
LDFLAGS := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS    := -L$(DEVKITPRO)/portlibs/switch/lib -lavcodec -ldav1d -lswresample -lswscale -lavutil -lz -L$(DEVKITPRO)/libnx/lib -lnx -lm

include ../gles_nx/port/gles_nx.mk
CFLAGS += $(GLES_NX_CFLAGS)
LIBS   := $(GLES_NX_LIBS) $(LIBS)

include ../jni_fake_nx/jni_fake_nx.mk
CFLAGS += $(JNI_FAKE_NX_CFLAGS)
LIBS   := $(JNI_FAKE_NX_LIBS) $(LIBS)

include ../libandroid_nx/libandroid_nx.mk
CFLAGS += $(LIBANDROID_NX_CFLAGS)

BIONIC := so_loader.c bionic_tls.c b_errno.c b_thread.c b_stdio.c b_fs.c b_time.c b_mem.c b_dl.c b_misc.c b_net.c b_table.c b_prof.c
OBJS   := $(BUILD)/main.o $(BUILD)/webview_qr.o $(BUILD)/pad_input.o $(BUILD)/qrcodegen.o $(BUILD)/sles_stub.o $(BUILD)/mediacodec_nx.o $(BUILD)/jni_invoke_a64.o $(BUILD)/jni_invoke_a64_s.o \
          $(BIONIC:%.c=$(BUILD)/bionic_%.o) \
          $(GLES_NX_OBJS) $(JNI_FAKE_NX_OBJS) $(LIBANDROID_NX_OBJS)

.PHONY: all clean
all: $(TARGET).nro

$(BUILD):
	mkdir -p $@

$(BUILD)/main.o: source/main.c source/pad_input.h ../jni_fake_nx/jni_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/webview_qr.o: source/webview_qr.c source/webview_qr.h source/webview_qr_caption.h source/battle_menu_mask.h source/qrcodegen/qrcodegen.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/pad_input.o: source/pad_input.c source/pad_input.h source/webview_qr.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/qrcodegen.o: source/qrcodegen/qrcodegen.c source/qrcodegen/qrcodegen.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/sles_stub.o: source/sles_stub.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/mediacodec_nx.o: source/mediacodec_nx.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/jni_invoke_a64.o: source/jni_invoke_a64.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/jni_invoke_a64_s.o: source/jni_invoke_a64.S | $(BUILD)
	$(CC) -x assembler-with-cpp $(ARCH) -c $< -o $@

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
