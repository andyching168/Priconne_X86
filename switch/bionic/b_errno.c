// SPDX-License-Identifier: MIT
// errno: the guest sees Linux's numbers in its own per-thread slot; newlib's differ from 35 up.
#include "bionic_internal.h"

#include <string.h>

typedef struct {
    int linux_no, host_no;
} ErrnoPair;

// Linux's asm-generic numbers beside newlib's (devkitA64's sys/errno.h, by number: most of its names are hidden
// behind feature macros). 1-34 are the same on both.
static const ErrnoPair k_errno[] = {
    {35, 45}, {36, 91}, {37, 46}, {38, 88}, {39, 90}, {40, 92}, {42, 35}, {43, 36}, {44, 37}, {45, 38}, {46, 39},
    {47, 40}, {48, 41}, {49, 42}, {50, 43}, {51, 44}, {52, 50}, {53, 51}, {54, 52}, {55, 53}, {56, 54}, {57, 55},
    {59, 57}, {60, 60}, {61, 61}, {62, 62}, {63, 63}, {64, 64}, {65, 65}, {66, 66}, {67, 67}, {68, 68}, {69, 69},
    {70, 70}, {71, 71}, {72, 74}, {73, 76}, {74, 77}, {75, 139}, {76, 80}, {77, 81}, {78, 82}, {79, 83}, {80, 84},
    {81, 85}, {82, 86}, {83, 87}, {84, 138}, {86, 143}, {87, 131}, {88, 108}, {89, 121}, {90, 122}, {91, 107},
    {92, 109}, {93, 123}, {94, 124}, {95, 95}, {95, 134}, {96, 96}, {97, 106}, {98, 112}, {99, 125}, {100, 115},
    {101, 114}, {102, 126}, {103, 113}, {104, 104}, {105, 105}, {106, 127}, {107, 128}, {108, 110}, {109, 129},
    {110, 116}, {111, 111}, {112, 117}, {113, 118}, {114, 120}, {115, 119}, {116, 133}, {122, 132}, {123, 135},
    {125, 140}, {130, 142}, {131, 141},
};

int bionic_errno_to_linux(int host) {
    if (host <= 34) return host;
    for (size_t i = 0; i < sizeof k_errno / sizeof *k_errno; i++)
        if (k_errno[i].host_no == host) return k_errno[i].linux_no;
    return L_EINVAL;
}

int bionic_errno_from_linux(int lnx) {
    if (lnx <= 34) return lnx;
    for (size_t i = 0; i < sizeof k_errno / sizeof *k_errno; i++)
        if (k_errno[i].linux_no == lnx) return k_errno[i].host_no;
    return EINVAL;
}

int* bionic_errno_slot(void) { return &bthread_self()->guest_errno; }

// bionic's __errno: the guest's own slot, never newlib's errno
static int* b___errno(void) { return bionic_errno_slot(); }

static char* b_strerror(int lnx) { return strerror(bionic_errno_from_linux(lnx)); }

// POSIX strerror_r (bionic's strerror_r), returning an errno
static int b_strerror_r(int lnx, char* buf, size_t len) {
    const char* s = strerror(bionic_errno_from_linux(lnx));
    size_t n = strlen(s);
    if (!len) return L_ERANGE;
    if (n >= len) {
        memcpy(buf, s, len - 1);
        buf[len - 1] = 0;
        return L_ERANGE;
    }
    memcpy(buf, s, n + 1);
    return 0;
}

// GNU's, which returns the text
static char* b_gnu_strerror_r(int lnx, char* buf, size_t len) {
    b_strerror_r(lnx, buf, len);
    return buf;
}

static void b_perror(const char* s) {
    const char* msg = strerror(bionic_errno_from_linux(*bionic_errno_slot()));
    BLOG("%s%s%s\n", s && *s ? s : "", s && *s ? ": " : "", msg);
}

const SoSymbol b_errno_symbols[] = {
    {"__errno", (void*)b___errno},
    {"strerror", (void*)b_strerror},
    {"strerror_r", (void*)b_strerror_r},
    {"__gnu_strerror_r", (void*)b_gnu_strerror_r},
    {"perror", (void*)b_perror},
    {NULL, NULL},
};
