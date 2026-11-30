// SPDX-License-Identifier: GPL-3.0-or-later
// Links the whole GLES/EGL side and lists its symbols.
#include "../gles_nx.h"
#include <stdio.h>
#include <string.h>
#include <switch.h>

int main(void) {
    consoleInit(NULL);
    size_t n = 0;
    const SoSymbol* s = gles_nx_symbols(&n);
    printf("gles_nx: %zu symbols\n", n);
    const char* want[] = {"eglGetDisplay", "eglSwapBuffers", "glClear", "glDrawArrays", "glCompileShader",
                          "glTexImage2D", "glGetString", "eglGetProcAddress"};
    for (size_t k = 0; k < sizeof want / sizeof *want; ++k)
        for (size_t i = 0; i < n; ++i)
            if (!strcmp(s[i].name, want[k])) printf("  %s -> %p\n", s[i].name, s[i].addr);
    printf("window %p\n", gles_nx_native_window());
    printf("press + to exit\n");
    consoleUpdate(NULL);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
    }
    gles_nx_shutdown();
    consoleExit(NULL);
    return 0;
}
