/* SPDX-License-Identifier: MIT */
/* The host side the M2 guest (guest/gles_tri.c) is handed: shared by the runner and the guest. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct GuestHost {
    void* window;                              /* the ANativeWindow* token for eglCreateWindowSurface */
    void (*log)(const char* fmt, ...);         /* printf-style, one line per call (no trailing newline needed) */
    int frames;                                /* frames to render in the main loop */
    bool (*should_quit)(void);                 /* true when the user asks to stop early */
    uint64_t (*now_us)(void);                  /* monotonic microseconds */
} GuestHost;

/* the guest's export: returns the number of failed checks (0 = all passed) */
int gles_tri_main(const GuestHost* host);
