# SPDX-License-Identifier: GPL-3.0-or-later
# M2: the build of ScarletNX's EGL and GLES 2/3 over Vulkan (src/android/bridge/{hle_egl,hle_gles,gles*}.c,
# src/common/gpu/gl, src/glslc), the adapter and vk sources, and this port's own, for a target Makefile:
#
#     include ../gles_nx/port/gles_nx.mk        (after the target's CC, CFLAGS, ARCH, BUILD, DEVKITPRO and PKGCONF)
#
# The target gets
#     GLES_NX_OBJS    every object, under $(BUILD)/gles_nx/
#     GLES_NX_CFLAGS  include paths for the target's own sources that include gles_nx.h
#     GLES_NX_LIBS    nxvk, libnx and the C++ runtime it needs, for the link line
#     GLES_NX_GENERATED  the generated headers (a target's objects that include ScarletNX's headers need them)
# The ScarletNX sources are third_party/scarletnx/src, never edited: our shim headers (gles_nx/include) shadow the ones
# the Switch lacks (jni.h, volk.h) and -D/-include flags and port/*.c supply the rest.
# SPIR-V: the shaders compile with glslangValidator and spirv-opt as cmake/glsl.cmake does, into the same
# `const u32 NAME[]` / `const u64 NAME_size` C files. glslc_keywords.inc: tools/glslc_kwgen (from third_party), built for
# the build host.

GLES_NX_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
GLES_NX_SNX := $(GLES_NX_DIR)/../third_party/scarletnx/src
GLES_NX_B   := $(BUILD)/gles_nx
GLES_NX_GEN := $(GLES_NX_B)/gen
VK_HEADERS  ?= /opt/vkheaders
HOSTCC      ?= gcc
GLSLANG     ?= glslangValidator
SPIRV_OPT   ?= spirv-opt
PKGCONF     ?= $(DEVKITPRO)/portlibs/switch/bin/aarch64-none-elf-pkg-config

GLES_NX_CFLAGS := -I$(GLES_NX_DIR) -I$(GLES_NX_DIR)/include -I$(VK_HEADERS) $(shell $(PKGCONF) --cflags nxvk)
# what the ScarletNX files are built with: C23 with GNU extensions, POSIX and GNU names (newlib hides them
# otherwise); nxvk has the Vulkan commands as prototypes (no VK_NO_PROTOTYPES: the volk.h shim loads nothing)
GLES_NX_SNX_CFLAGS := -std=gnu2x -D_GNU_SOURCE -I$(GLES_NX_SNX) -I$(GLES_NX_GEN)/include -I$(GLES_NX_GEN)/glslc \
                      -I$(GLES_NX_DIR)/port -include $(GLES_NX_DIR)/port/snx_switch.h \
                      -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers
GLES_NX_LIBS := $(shell $(PKGCONF) --static --libs nxvk) -L$(DEVKITPRO)/libnx/lib -lnx -lstdc++ -lm -pthread

GLES_NX_SNX_SRCS := $(addprefix android/bridge/,gles2.c gles2_draw.c gles2_object.c gles2_program.c gles_vk.c \
                                                hle_egl.c hle_gles.c) \
                    $(patsubst $(GLES_NX_SNX)/%,%,$(wildcard $(GLES_NX_SNX)/common/gpu/gl/*.c)) \
                    $(patsubst $(GLES_NX_SNX)/%,%,$(wildcard $(GLES_NX_SNX)/glslc/*.c))
GLES_NX_OWN_SRCS := $(wildcard $(GLES_NX_DIR)/port/hle_nx.c $(GLES_NX_DIR)/port/gles_nx.c $(GLES_NX_DIR)/port/nx_*.c)
GLES_NX_ADP_SRCS := $(wildcard $(GLES_NX_DIR)/adapter/*.c $(GLES_NX_DIR)/adapter/*.S)
GLES_NX_VK_SRCS  := $(wildcard $(GLES_NX_DIR)/vk/*.c)
# weak fallbacks only while the adapter or the vk side is not there
ifeq ($(strip $(GLES_NX_ADP_SRCS)),)
GLES_NX_OWN_SRCS += $(GLES_NX_DIR)/port/weak_adapter.c
endif
ifeq ($(strip $(GLES_NX_VK_SRCS)),)
GLES_NX_OWN_SRCS += $(GLES_NX_DIR)/port/weak_vk.c
endif

# the shaders, as file:symbol:header (the files are in android/bridge)
GLES_NX_SHADERS := compose.vert:android_compose_vert_spv:compose_vert_spv.h \
                   compose.frag:android_compose_frag_spv:compose_frag_spv.h \
                   gles.vert:android_gles_vert_spv:gles_vert_spv.h \
                   gles.frag:android_gles_frag_spv:gles_frag_spv.h \
                   gles_rgb.comp:android_gles_rgb_comp_spv:gles_rgb_comp_spv.h \
                   gles_expand.comp:android_gles_expand_comp_spv:gles_expand_comp_spv.h
gnx_field = $(word $(2),$(subst :, ,$(1)))
GLES_NX_SPV_HDRS := $(foreach s,$(GLES_NX_SHADERS),$(GLES_NX_GEN)/include/android/bridge/$(call gnx_field,$(s),3))
GLES_NX_SPV_OBJS := $(foreach s,$(GLES_NX_SHADERS),$(GLES_NX_GEN)/spirv/$(call gnx_field,$(s),2).o)
GLES_NX_GENERATED := $(GLES_NX_SPV_HDRS) $(GLES_NX_GEN)/glslc/glslc_keywords.inc

GLES_NX_OBJS := $(GLES_NX_SPV_OBJS) \
    $(addprefix $(GLES_NX_B)/snx/,$(GLES_NX_SNX_SRCS:.c=.o)) \
    $(foreach f,$(GLES_NX_OWN_SRCS) $(GLES_NX_ADP_SRCS) $(GLES_NX_VK_SRCS),$(GLES_NX_B)/own/$(notdir $(f)).o)

# ---- SPIR-V ----
define GNX_SPV_RULE
$(GLES_NX_GEN)/spirv/$(call gnx_field,$(1),2).spv: $(GLES_NX_SNX)/android/bridge/$(call gnx_field,$(1),1)
	@mkdir -p $$(@D)
	$(GLSLANG) -V --target-env vulkan1.1 -g0 -I$(GLES_NX_SNX) -o $$@ $$<
$(GLES_NX_GEN)/spirv/$(call gnx_field,$(1),2).opt.spv: $(GLES_NX_GEN)/spirv/$(call gnx_field,$(1),2).spv
	$(SPIRV_OPT) -O --target-env=vulkan1.1 $$< -o $$@
$(GLES_NX_GEN)/spirv/$(call gnx_field,$(1),2).c: $(GLES_NX_GEN)/spirv/$(call gnx_field,$(1),2).opt.spv
	@echo "/* Generated from android/bridge/$(call gnx_field,$(1),1) by glslang and spirv-opt (gles_nx.mk). Do not edit. */" > $$@
	@echo '#include "android/bridge/$(call gnx_field,$(1),3)"' >> $$@
	@echo '// clang-format off' >> $$@
	@echo 'const u32 $(call gnx_field,$(1),2)[] = {' >> $$@
	@od -An -v -tx4 -w32 $$< | sed -e 's/ \([0-9a-f]\{8\}\)/0x\1u, /g' -e 's/ *$$$$//' >> $$@
	@echo '};' >> $$@
	@echo '// clang-format on' >> $$@
	@echo 'const u64 $(call gnx_field,$(1),2)_size = sizeof $(call gnx_field,$(1),2);' >> $$@
$(GLES_NX_GEN)/include/android/bridge/$(call gnx_field,$(1),3):
	@mkdir -p $$(@D)
	@printf '%s\n' '/* Generated by gles_nx.mk. Do not edit. */' \
	    '#ifndef GNX_$(call gnx_field,$(1),2)_H' '#define GNX_$(call gnx_field,$(1),2)_H' \
	    '#include "common/cpu/aarch64/cpu.h"' '' \
	    'extern const u32 $(call gnx_field,$(1),2)[];' \
	    'extern const u64 $(call gnx_field,$(1),2)_size; /* in bytes */' '' '#endif' > $$@
$(GLES_NX_GEN)/spirv/$(call gnx_field,$(1),2).o: $(GLES_NX_GEN)/spirv/$(call gnx_field,$(1),2).c $(GLES_NX_GEN)/include/android/bridge/$(call gnx_field,$(1),3)
	$(CC) $(CFLAGS) $(GLES_NX_CFLAGS) $(GLES_NX_SNX_CFLAGS) -w -c $$< -o $$@
endef
$(foreach s,$(GLES_NX_SHADERS),$(eval $(call GNX_SPV_RULE,$(s))))
.SECONDARY: $(patsubst %.o,%.c,$(GLES_NX_SPV_OBJS)) $(patsubst %.o,%.spv,$(GLES_NX_SPV_OBJS)) \
            $(patsubst %.o,%.opt.spv,$(GLES_NX_SPV_OBJS))

# ---- glslc's keyword hash ----
$(GLES_NX_GEN)/kwgen: $(GLES_NX_SNX)/../tools/glslc_kwgen/glslc_kwgen.c $(GLES_NX_SNX)/glslc/builtins.c
	@mkdir -p $(@D)
	$(HOSTCC) -std=gnu2x -O1 -I$(GLES_NX_SNX) -o $@ $^
$(GLES_NX_GEN)/glslc/glslc_keywords.inc: $(GLES_NX_GEN)/kwgen $(GLES_NX_SNX)/glslc/internal.h
	@mkdir -p $(@D)
	$< $@

# ---- objects ----
$(GLES_NX_B)/snx/%.o: $(GLES_NX_SNX)/%.c $(GLES_NX_GENERATED) $(GLES_NX_DIR)/port/snx_switch.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(GLES_NX_CFLAGS) $(GLES_NX_SNX_CFLAGS) -c $< -o $@

# our own files: the same flags (they include ScarletNX's headers too)
$(GLES_NX_B)/own/%.c.o: $(GLES_NX_DIR)/port/%.c $(GLES_NX_GENERATED)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(GLES_NX_CFLAGS) $(GLES_NX_SNX_CFLAGS) -c $< -o $@
$(GLES_NX_B)/own/%.c.o: $(GLES_NX_DIR)/adapter/%.c $(GLES_NX_GENERATED)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(GLES_NX_CFLAGS) $(GLES_NX_SNX_CFLAGS) -c $< -o $@
$(GLES_NX_B)/own/%.S.o: $(GLES_NX_DIR)/adapter/%.S
	@mkdir -p $(@D)
	$(CC) -x assembler-with-cpp $(ARCH) -I$(GLES_NX_DIR) -c $< -o $@
$(GLES_NX_B)/own/%.c.o: $(GLES_NX_DIR)/vk/%.c $(GLES_NX_GENERATED)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(GLES_NX_CFLAGS) $(GLES_NX_SNX_CFLAGS) -c $< -o $@
