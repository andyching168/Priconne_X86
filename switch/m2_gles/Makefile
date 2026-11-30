# SPDX-License-Identifier: MIT
# Build inside switch/docker's image (see switch/build.sh).
#   make guest         build and check libgles_tri.so only (needs no Switch toolchain parts besides clang)
#   make check-imports list the guest's undefined symbols and verify the 35 EGL/GLES names the game imports directly
#   make               the runner, m2_gles.nro (needs ../gles_nx/port/gles_nx.mk; until then: guest + main.o only)
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: build with switch/build.sh)
endif

.DEFAULT_GOAL := all
TARGET   := m2_gles
BUILD    := build
APP_TITLE   := M2 GLES Triangle
APP_AUTHOR  := Priconne_X86
APP_VERSION := 0.1.0

PREFIX   := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC       := $(PREFIX)gcc
TOOLS    := $(DEVKITPRO)/tools/bin

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS   := -g -O2 -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fdata-sections $(ARCH) \
            -D__SWITCH__ -I$(DEVKITPRO)/libnx/include -I$(DEVKITPRO)/portlibs/switch/include -Isource -I../bionic \
            -I../gles_nx -I$(BUILD)
LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS     := -L$(DEVKITPRO)/portlibs/switch/lib -lz -L$(DEVKITPRO)/libnx/lib -lnx -lm

# the guest: an Android AArch64 library, as the NDK's clang would make it (16 KiB pages, GNU hash, BIND_NOW)
GUEST_CC     := clang
GUEST_CFLAGS := --target=aarch64-linux-android29 -ffreestanding -O2 -fPIC -fstack-protector-strong -fvisibility=hidden \
                -nostdlib -shared -fuse-ld=lld -Wall -Wextra -Werror -Wl,-z,max-page-size=16384 -Wl,--hash-style=gnu \
                -Wl,-z,now -Wl,-soname,libgles_tri.so

# the EGL/GLES layer's build: GLES_NX_OBJS, GLES_NX_CFLAGS, GLES_NX_LIBS (written by the gles_nx worker)
-include ../gles_nx/port/gles_nx.mk
ifneq ($(strip $(GLES_NX_OBJS)),)
HAVE_GLES_NX := 1
CFLAGS += $(GLES_NX_CFLAGS)
LIBS   := $(GLES_NX_LIBS) $(LIBS)
endif

SRCS     := main.c host_shims.c
# the native bionic layer and the loader, shared with the game's runner
BIONIC   := so_loader.c bionic_tls.c b_errno.c b_thread.c b_stdio.c b_fs.c b_time.c b_mem.c b_dl.c b_misc.c b_net.c b_table.c b_prof.c
OBJS     := $(SRCS:%.c=$(BUILD)/%.o) $(BIONIC:%.c=$(BUILD)/bionic_%.o) $(BUILD)/libgles_tri_so.o $(GLES_NX_OBJS)

# the 35 EGL/GLES names the game's libraries import directly
DIRECT_IMPORTS := eglChooseConfig eglCreateContext eglCreatePbufferSurface eglCreateWindowSurface eglDestroyContext \
    eglDestroySurface eglGetConfigAttrib eglGetCurrentContext eglGetCurrentSurface eglGetDisplay eglGetError \
    eglGetProcAddress eglInitialize eglMakeCurrent eglQueryString eglQuerySurface eglSurfaceAttrib eglSwapBuffers \
    eglSwapInterval eglTerminate glActiveTexture glBindBuffer glBindTexture glBufferData glDeleteBuffers \
    glDeleteTextures glGenBuffers glGenTextures glGetError glGetIntegerv glGetString glTexImage2D glTexParameterf \
    glTexParameteri glTexSubImage2D

.PHONY: all guest check-imports clean
ifdef HAVE_GLES_NX
all: $(TARGET).nro
else
all: guest $(BUILD)/main.o
	@echo "note: ../gles_nx/port/gles_nx.mk not found (or empty): built the guest and main.o only, no $(TARGET).nro"
endif

guest: $(BUILD)/libgles_tri.so check-imports

$(BUILD):
	mkdir -p $@

$(BUILD)/libgles_tri.so: guest/gles_tri.c guest/gl_min.h source/m2_host.h | $(BUILD)
	$(GUEST_CC) $(GUEST_CFLAGS) -o $@ $<
	@llvm-readelf -d $@ | grep -q GNU_HASH || (echo "libgles_tri.so has no GNU hash" && false)
	@llvm-objdump -d $@ | grep -qi tpidr_el0 || (echo "libgles_tri.so does not read TPIDR_EL0 for its canary" && false)

check-imports: $(BUILD)/libgles_tri.so
	@llvm-nm -D --undefined-only $< | awk '{print $$NF}' | sort > $(BUILD)/guest_imports.txt
	@echo "undefined symbols of libgles_tri.so:"; sed 's/^/  /' $(BUILD)/guest_imports.txt
	@missing=0; for s in $(DIRECT_IMPORTS); do \
	    grep -qx $$s $(BUILD)/guest_imports.txt || { echo "NOT IMPORTED: $$s"; missing=1; }; done; \
	  [ $$missing = 0 ] && echo "all $(words $(DIRECT_IMPORTS)) direct EGL/GLES names are imported"; \
	  [ $$missing = 0 ]

$(BUILD)/libgles_tri_so.o $(BUILD)/libgles_tri_so.h: $(BUILD)/libgles_tri.so
	cd $(BUILD) && $(TOOLS)/bin2s -a 4096 -H libgles_tri_so.h libgles_tri.so > libgles_tri_so.s
	$(CC) -x assembler-with-cpp $(ARCH) -c $(BUILD)/libgles_tri_so.s -o $(BUILD)/libgles_tri_so.o

$(BUILD)/main.o: source/main.c source/m2_host.h $(BUILD)/libgles_tri_so.h | $(BUILD)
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
