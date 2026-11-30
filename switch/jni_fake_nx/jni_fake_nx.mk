# SPDX-License-Identifier: MIT
# Reusable Makefile fragment for Switch targets that link jni_fake (no_std).
# Requires ../jni_fake_nx/build/libjni_fake.a (built by switch/jni_fake_nx/build_rust.sh).

JNI_FAKE_NX_DIR := ../jni_fake_nx

JNI_FAKE_NX_CFLAGS := -I$(JNI_FAKE_NX_DIR)/build
JNI_FAKE_NX_OBJS   := $(BUILD)/jni_fake_pal_nx.o $(BUILD)/jni_fake_varargs_nx.o
JNI_FAKE_NX_LIBS   := $(JNI_FAKE_NX_DIR)/build/libjni_fake.a

$(BUILD)/jni_fake_pal_nx.o: $(JNI_FAKE_NX_DIR)/pal_nx.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/jni_fake_varargs_nx.o: $(JNI_FAKE_NX_DIR)/jni_varargs_nx.c $(JNI_FAKE_NX_DIR)/jni_varargs_nx.h $(JNI_FAKE_NX_DIR)/jni_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
