// SPDX-License-Identifier: MIT
// Time: Linux's clock ids (newlib numbers them otherwise), bionic's struct tm (with tm_gmtoff and tm_zone, 56 bytes
// where newlib's is 36), and sleeps on svcSleepThread.
#include "bionic_internal.h"

#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

uint64_t bclock_monotonic_ns(void); // b_thread.c
uint64_t bclock_realtime_ns(void);

enum { LCLOCK_REALTIME = 0, LCLOCK_MONOTONIC = 1, LCLOCK_PROCESS_CPUTIME = 2, LCLOCK_THREAD_CPUTIME = 3,
       LCLOCK_MONOTONIC_RAW = 4, LCLOCK_REALTIME_COARSE = 5, LCLOCK_MONOTONIC_COARSE = 6, LCLOCK_BOOTTIME = 7,
       LCLOCK_REALTIME_ALARM = 8, LCLOCK_BOOTTIME_ALARM = 9 };

static uint64_t g_start_ns;

static int clock_ns(int clk, uint64_t* ns) {
    switch (clk) {
    case LCLOCK_REALTIME:
    case LCLOCK_REALTIME_COARSE:
    case LCLOCK_REALTIME_ALARM: *ns = bclock_realtime_ns(); return 0;
    case LCLOCK_MONOTONIC:
    case LCLOCK_MONOTONIC_RAW:
    case LCLOCK_MONOTONIC_COARSE:
    case LCLOCK_BOOTTIME:
    case LCLOCK_BOOTTIME_ALARM: *ns = bclock_monotonic_ns(); return 0;
    case LCLOCK_PROCESS_CPUTIME:
    case LCLOCK_THREAD_CPUTIME: *ns = bclock_monotonic_ns() - g_start_ns; return 0;
    }
    return -1;
}

static int b_clock_gettime(int clk, struct timespec* ts) {
    uint64_t ns;
    if (clock_ns(clk, &ns)) return berr(L_EINVAL);
    ts->tv_sec = (time_t)(ns / 1000000000ull);
    ts->tv_nsec = (long)(ns % 1000000000ull);
    return 0;
}
static int b_clock_getres(int clk, struct timespec* ts) {
    uint64_t ns;
    if (clock_ns(clk, &ns)) return berr(L_EINVAL);
    if (ts) {
        ts->tv_sec = 0;
        ts->tv_nsec = 53; // the 19.2 MHz system counter
    }
    return 0;
}

static void sleep_ns(int64_t ns) {
    if (ns > 0) svcSleepThread(ns);
}
static int b_nanosleep(const struct timespec* req, struct timespec* rem) {
    sleep_ns((int64_t)req->tv_sec * 1000000000ll + req->tv_nsec);
    if (rem) rem->tv_sec = rem->tv_nsec = 0;
    return 0;
}
// returns the error itself, as POSIX's clock_nanosleep does
static int b_clock_nanosleep(int clk, int flags, const struct timespec* req, struct timespec* rem) {
    int64_t ns = (int64_t)req->tv_sec * 1000000000ll + req->tv_nsec;
    if (flags & 1) { // TIMER_ABSTIME
        uint64_t now;
        if (clock_ns(clk, &now)) return L_EINVAL;
        ns -= (int64_t)now;
    }
    sleep_ns(ns);
    if (rem) rem->tv_sec = rem->tv_nsec = 0;
    return 0;
}
static int b_usleep(unsigned us) { sleep_ns((int64_t)us * 1000); return 0; }
static unsigned b_sleep(unsigned s) { sleep_ns((int64_t)s * 1000000000ll); return 0; }

static int b_gettimeofday(struct timeval* tv, void* tz) {
    (void)tz;
    uint64_t ns = bclock_realtime_ns();
    tv->tv_sec = (time_t)(ns / 1000000000ull);
    tv->tv_usec = (suseconds_t)((ns / 1000) % 1000000);
    return 0;
}
static time_t b_time(time_t* t) {
    time_t now = (time_t)(bclock_realtime_ns() / 1000000000ull);
    if (t) *t = now;
    return now;
}
// bionic's CLOCKS_PER_SEC is 1000000
static long b_clock(void) { return (long)((bclock_monotonic_ns() - g_start_ns) / 1000); }

// ---- struct tm ----

typedef struct {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    long tm_gmtoff;
    const char* tm_zone;
} BTm;
_Static_assert(sizeof(BTm) == 56, "bionic's struct tm is 56 bytes on LP64");

static void to_btm(const struct tm* h, BTm* b, long gmtoff, const char* zone) {
    b->tm_sec = h->tm_sec;
    b->tm_min = h->tm_min;
    b->tm_hour = h->tm_hour;
    b->tm_mday = h->tm_mday;
    b->tm_mon = h->tm_mon;
    b->tm_year = h->tm_year;
    b->tm_wday = h->tm_wday;
    b->tm_yday = h->tm_yday;
    b->tm_isdst = h->tm_isdst;
    b->tm_gmtoff = gmtoff;
    b->tm_zone = zone;
}
static void from_btm(const BTm* b, struct tm* h) {
    memset(h, 0, sizeof *h);
    h->tm_sec = b->tm_sec;
    h->tm_min = b->tm_min;
    h->tm_hour = b->tm_hour;
    h->tm_mday = b->tm_mday;
    h->tm_mon = b->tm_mon;
    h->tm_year = b->tm_year;
    h->tm_wday = b->tm_wday;
    h->tm_yday = b->tm_yday;
    h->tm_isdst = b->tm_isdst;
}

// the console's time zone offset: newlib's localtime knows none, so local time is UTC plus this
static long g_gmtoff;
static char g_zone[16] = "UTC";

static BTm* b_gmtime_r(const time_t* t, BTm* out) {
    struct tm h;
    if (!gmtime_r(t, &h)) return NULL;
    to_btm(&h, out, 0, "UTC");
    return out;
}
static BTm* b_localtime_r(const time_t* t, BTm* out) {
    time_t lt = *t + g_gmtoff;
    struct tm h;
    if (!gmtime_r(&lt, &h)) return NULL;
    to_btm(&h, out, g_gmtoff, g_zone);
    return out;
}
static BTm* b_gmtime(const time_t* t) {
    static __thread BTm tm;
    return b_gmtime_r(t, &tm);
}
static BTm* b_localtime(const time_t* t) {
    static __thread BTm tm;
    return b_localtime_r(t, &tm);
}
static time_t b_timegm(BTm* b) {
    struct tm h;
    from_btm(b, &h);
    // mktime in newlib without a TZ is UTC
    time_t r = mktime(&h);
    to_btm(&h, b, 0, "UTC");
    return r;
}
static time_t b_mktime(BTm* b) {
    struct tm h;
    from_btm(b, &h);
    time_t r = mktime(&h) - g_gmtoff;
    time_t back = r;
    b_localtime_r(&back, b);
    return r;
}
static size_t b_strftime(char* s, size_t max, const char* fmt, const BTm* b) {
    struct tm h;
    from_btm(b, &h);
    return strftime(s, max, fmt, &h);
}
static size_t b_strftime_l(char* s, size_t max, const char* fmt, const BTm* b, void* loc) {
    (void)loc;
    return b_strftime(s, max, fmt, b);
}
static void b_tzset(void) {}

void btime_init(void) {
    g_start_ns = bclock_monotonic_ns();
    // the console's time zone, from its location's rule (16 KiB: static, not on the stack)
    static TimeZoneRule rule;
    TimeLocationName name;
    TimeCalendarTime cal;
    TimeCalendarAdditionalInfo info;
    if (R_SUCCEEDED(timeGetDeviceLocationName(&name)) && R_SUCCEEDED(timeLoadTimeZoneRule(&name, &rule)) &&
        R_SUCCEEDED(timeToCalendarTime(&rule, (u64)(bclock_realtime_ns() / 1000000000ull), &cal, &info))) {
        g_gmtoff = info.offset;
        snprintf(g_zone, sizeof g_zone, "%.8s", info.timezoneName);
    }
}

#define F(name) {#name, (void*)b_##name}
const SoSymbol b_time_symbols[] = {
    F(clock_gettime), F(clock_getres), F(nanosleep), F(clock_nanosleep), F(usleep), F(sleep), F(gettimeofday),
    F(time), F(clock), F(gmtime_r), F(localtime_r), F(gmtime), F(localtime), F(timegm), F(mktime), F(strftime),
    F(strftime_l), F(tzset),
    {NULL, NULL},
};
