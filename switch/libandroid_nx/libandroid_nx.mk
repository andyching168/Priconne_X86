# SPDX-License-Identifier: MIT
# Reusable Makefile fragment for Switch targets using libandroid_nx (M4).

LIBANDROID_NX_DIR    := ../libandroid_nx
LIBANDROID_NX_CFLAGS := -I$(LIBANDROID_NX_DIR)
LIBANDROID_NX_OBJS   := $(BUILD)/libandroid_apk_zip.o $(BUILD)/libandroid_nx.o

$(BUILD)/libandroid_apk_zip.o: $(LIBANDROID_NX_DIR)/apk_zip.c $(LIBANDROID_NX_DIR)/apk_zip.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/libandroid_nx.o: $(LIBANDROID_NX_DIR)/libandroid_nx.c $(LIBANDROID_NX_DIR)/libandroid_nx.h $(LIBANDROID_NX_DIR)/apk_zip.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
