// SPDX-License-Identifier: MIT
// Remote SD card access over nxlink, so the dev loop never needs the card pulled:
//   switch/sdtool.sh ls    sdmc:/atmosphere/crash_reports
//   switch/sdtool.sh cat   sdmc:/atmosphere/contents/430000000000000B/config.cfg
//   switch/sdtool.sh write sdmc:/path "text"          (replaces the file; \n in the text is a newline)
//   switch/sdtool.sh newest sdmc:/dir                (cat the most recently written file in a folder)
//   switch/sdtool.sh rm    sdmc:/path
//   switch/sdtool.sh mkdir sdmc:/path
//   switch/sdtool.sh mv    sdmc:/from sdmc:/to          (rename or move; refuses to replace an existing file)
//   switch/sdtool.sh netbench PORT READSIZE            (TCP receive speed: reads and discards what the PC sends;
//                                                     --bigsock anywhere uses ftpd's socket buffers instead)
//   switch/sdtool.sh httpbench HOST PATH READSIZE      (plain-HTTP GET from the internet, body discarded, timed)
//   switch/sdtool.sh wlan                              (read only: the WLAN country codes in PRODINFO, the region)
//   switch/sdtool.sh reboot                           (reboots the console, e.g. to restart sysmodules)
// Several commands can be chained with ';' as separate arguments. Output goes back through nxlink.
#include <switch.h>

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void do_ls(const char* path) {
    DIR* d = opendir(path);
    if (!d) {
        printf("ls %s: %s\n", path, strerror(errno));
        return;
    }
    struct dirent* e;
    while ((e = readdir(d))) {
        char full[1024];
        snprintf(full, sizeof full, "%s/%s", path, e->d_name);
        struct stat st;
        if (stat(full, &st) == 0)
            printf("%c %12lld %s\n", S_ISDIR(st.st_mode) ? 'd' : '-', (long long)st.st_size, e->d_name);
        else
            printf("? %12s %s\n", "", e->d_name);
    }
    closedir(d);
}

static void do_cat(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        printf("cat %s: %s\n", path, strerror(errno));
        return;
    }
    char buf[4096];
    size_t n;
    bool binary = false;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        for (size_t i = 0; i < n && !binary; i++)
            if (buf[i] == 0) binary = true;
        if (binary) {
            for (size_t i = 0; i < n; i++) printf("%02x", (unsigned char)buf[i]);
        } else {
            fwrite(buf, 1, n, stdout);
        }
    }
    if (binary) printf("\n(binary: hex)\n");
    fclose(f);
    printf("\n");
}

static void do_write(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    if (!f) {
        printf("write %s: %s\n", path, strerror(errno));
        return;
    }
    for (const char* p = text; *p; p++) {
        if (p[0] == '\\' && p[1] == 'n') {
            fputc('\n', f);
            p++;
        } else {
            fputc(*p, f);
        }
    }
    fclose(f);
    printf("wrote %s\n", path);
}

// the WLAN regulatory codes as set:cal reads them from PRODINFO, and the system region; reads only
static void do_wlan(void) {
    Result rc = setcalInitialize();
    if (R_FAILED(rc)) {
        printf("wlan: setcalInitialize 0x%x\n", rc);
        return;
    }
    s32 count = 0, total = 0;
    SetCalCountryCode codes[128] = {0};
    rc = setcalGetWirelessLanCountryCodeCount(&count);
    printf("wlan: count %d (rc 0x%x)\n", count, rc);
    rc = setcalGetWirelessLanCountryCodes(&total, codes, 128);
    printf("wlan: codes %d (rc 0x%x):", total, rc);
    for (s32 i = 0; i < total && i < 128; i++)
        printf(" %.3s[%02x %02x %02x]", codes[i].code, (u8)codes[i].code[0], (u8)codes[i].code[1], (u8)codes[i].code[2]);
    printf("\n");
    setcalExit();
    if (R_SUCCEEDED(setInitialize())) {
        SetRegion region;
        if (R_SUCCEEDED(setGetRegionCode(&region))) printf("system region: %d (0 JPN 1 USA 2 EUR 3 AUS 4 HTK 5 CHN)\n", region);
        setExit();
    }
}

// TCP receive throughput: accept one connection, read until it closes, discard
static void do_netbench(const char* port_str, const char* size_str) {
    int port = atoi(port_str);
    size_t rsz = (size_t)atoi(size_str);
    if (rsz < 512 || rsz > 4 * 1024 * 1024) rsz = 8192;
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (bind(srv, (struct sockaddr*)&addr, sizeof addr) < 0 || listen(srv, 1) < 0) {
        printf("netbench: bind/listen %d failed: %s\n", port, strerror(errno));
        close(srv);
        return;
    }
    printf("READY %d\n", port);
    fflush(stdout);
    int cli = accept(srv, NULL, NULL);
    close(srv);
    if (cli < 0) {
        printf("netbench: accept failed: %s\n", strerror(errno));
        return;
    }
    int rcv = 0;
    socklen_t rl = sizeof rcv;
    getsockopt(cli, SOL_SOCKET, SO_RCVBUF, &rcv, &rl);
    char* buf = malloc(rsz);
    uint64_t total = 0, reads = 0, in_read = 0, t0 = armGetSystemTick();
    for (;;) {
        uint64_t a = armGetSystemTick();
        ssize_t r = read(cli, buf, rsz);
        in_read += armGetSystemTick() - a;
        if (r <= 0) break;
        total += (uint64_t)r;
        reads++;
    }
    double secs = (double)armTicksToNs(armGetSystemTick() - t0) / 1e9;
    printf("netbench: %llu bytes in %.2f s = %.2f MB/s | %llu reads of up to %zu (avg %.1f KB, %.3f ms in read) | SO_RCVBUF %d\n",
           (unsigned long long)total, secs, (double)total / 1048576.0 / secs, (unsigned long long)reads, rsz,
           reads ? (double)total / 1024.0 / (double)reads : 0.0, reads ? (double)armTicksToNs(in_read) / 1e6 / (double)reads : 0.0, rcv);
    free(buf);
    close(cli);
}

// download http://HOST/PATH over one TCP connection and time it (no TLS, nothing written)
static void do_httpbench(const char* host, const char* path, const char* size_str) {
    size_t rsz = (size_t)atoi(size_str);
    if (rsz < 512 || rsz > 4 * 1024 * 1024) rsz = 8192;
    struct addrinfo hints = {0}, *res = NULL;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    uint64_t t0 = armGetSystemTick();
    if (getaddrinfo(host, "80", &hints, &res) != 0 || !res) {
        printf("httpbench: getaddrinfo(%s) failed\n", host);
        return;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        printf("httpbench: connect failed: %s\n", strerror(errno));
        freeaddrinfo(res);
        close(fd);
        return;
    }
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &((struct sockaddr_in*)res->ai_addr)->sin_addr, ip, sizeof ip);
    freeaddrinfo(res);
    uint64_t t1 = armGetSystemTick();
    char req[512];
    int n = snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nUser-Agent: sdtool\r\n\r\n", path, host);
    send(fd, req, (size_t)n, 0);
    char* buf = malloc(rsz);
    uint64_t total = 0, reads = 0, in_read = 0, first = 0;
    for (;;) {
        uint64_t a = armGetSystemTick();
        ssize_t r = read(fd, buf, rsz);
        in_read += armGetSystemTick() - a;
        if (r <= 0) break;
        if (!first) first = armGetSystemTick();
        total += (uint64_t)r;
        reads++;
    }
    uint64_t t2 = armGetSystemTick();
    double body_s = first ? (double)armTicksToNs(t2 - first) / 1e9 : 0.0;
    printf("httpbench: %s (%s) %llu bytes, connect %.1f ms, first byte %.1f ms, then %.2f s = %.2f MB/s | %llu reads "
           "of up to %zu (avg %.1f KB, %.3f ms in read)\n",
           host, ip, (unsigned long long)total, (double)armTicksToNs(t1 - t0) / 1e6,
           first ? (double)armTicksToNs(first - t1) / 1e6 : 0.0, body_s, body_s > 0 ? (double)total / 1048576.0 / body_s : 0.0,
           (unsigned long long)reads, rsz, reads ? (double)total / 1024.0 / (double)reads : 0.0,
           reads ? (double)armTicksToNs(in_read) / 1e6 / (double)reads : 0.0);
    free(buf);
    close(fd);
}

// cat the newest file in a folder (by mtime, then by name): one run reads the latest crash or error report
static void do_newest(const char* dir) {
    DIR* d = opendir(dir);
    if (!d) {
        printf("newest %s: %s\n", dir, strerror(errno));
        return;
    }
    char best[1024] = "";
    time_t best_t = 0;
    struct dirent* e;
    while ((e = readdir(d))) {
        char full[1024];
        snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (!best[0] || st.st_mtime > best_t || (st.st_mtime == best_t && strcmp(full, best) > 0)) {
            best_t = st.st_mtime;
            snprintf(best, sizeof best, "%s", full);
        }
    }
    closedir(d);
    if (!best[0]) {
        printf("newest %s: no files\n", dir);
        return;
    }
    printf("== %s\n", best);
    do_cat(best);
}

static void do_recv(const char* port_str, const char* path) {
    int port = atoi(port_str);
    if (port <= 0 || port > 65535) {
        printf("recv: invalid port %s\n", port_str);
        return;
    }
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        printf("recv: socket failed: %s\n", strerror(errno));
        return;
    }
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (bind(srv, (struct sockaddr*)&addr, sizeof addr) < 0 || listen(srv, 1) < 0) {
        printf("recv: bind/listen %d failed: %s\n", port, strerror(errno));
        close(srv);
        return;
    }
    printf("READY %d\n", port);
    fflush(stdout);
    int cli = accept(srv, NULL, NULL);
    close(srv);
    if (cli < 0) {
        printf("recv: accept failed: %s\n", strerror(errno));
        return;
    }
    FILE* f = fopen(path, "wb");
    if (!f) {
        printf("recv: open %s failed: %s\n", path, strerror(errno));
        close(cli);
        return;
    }
    static uint8_t buf[256 * 1024];
    uint64_t total = 0;
    ssize_t n;
    while ((n = recv(cli, buf, sizeof buf, 0)) > 0) {
        if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) {
            printf("recv: write error after %llu bytes\n", (unsigned long long)total);
            break;
        }
        total += (uint64_t)n;
    }
    fclose(f);
    close(cli);
    printf("recv %s: %llu bytes\n", path, (unsigned long long)total);
    fflush(stdout);
}

int main(int argc, char** argv) {
    // --bigsock: mtheall/ftpd's socket buffers (1 MiB, up to 4 MiB, sb_efficiency 8) instead of libnx's defaults
    bool bigsock = false;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--bigsock") || !strcmp(argv[i], "bigsock")) bigsock = true;
    if (bigsock) {
        SocketInitConfig cfg = *socketGetDefaultInitConfig();
        cfg.tcp_tx_buf_size = 1 << 20;
        cfg.tcp_rx_buf_size = 1 << 20;
        cfg.tcp_tx_buf_max_size = 4 << 20;
        cfg.tcp_rx_buf_max_size = 4 << 20;
        cfg.sb_efficiency = 8;
        socketInitialize(&cfg);
    } else {
        socketInitializeDefault();
    }
    nxlinkStdio();
    bool reboot = false;
    // argv[0] is the NRO's path; commands follow, separated by ";"
    for (int i = 1; i < argc;) {
        const char* cmd = argv[i];
        const char* a = i + 1 < argc ? argv[i + 1] : "";
        const char* b = i + 2 < argc ? argv[i + 2] : "";
        int used = 1;
        if (!strcmp(cmd, ";") || !strcmp(cmd, "--bigsock") || !strcmp(cmd, "bigsock")) {
        } else if (!strcmp(cmd, "ls")) {
            do_ls(a);
            used = 2;
        } else if (!strcmp(cmd, "cat")) {
            do_cat(a);
            used = 2;
        } else if (!strcmp(cmd, "newest")) {
            do_newest(a);
            used = 2;
        } else if (!strcmp(cmd, "write")) {
            do_write(a, b);
            used = 3;
        } else if (!strcmp(cmd, "rm")) {
            printf("rm %s: %s\n", a, remove(a) == 0 ? "ok" : strerror(errno));
            used = 2;
        } else if (!strcmp(cmd, "mkdir")) {
            printf("mkdir %s: %s\n", a, mkdir(a, 0777) == 0 ? "ok" : strerror(errno));
            used = 2;
        } else if (!strcmp(cmd, "mv")) {
            struct stat st;
            if (stat(b, &st) == 0) printf("mv %s %s: target exists\n", a, b);
            else printf("mv %s %s: %s\n", a, b, rename(a, b) == 0 ? "ok" : strerror(errno));
            used = 3;
        } else if (!strcmp(cmd, "recv")) {
            do_recv(a, b);
            used = 3;
        } else if (!strcmp(cmd, "netbench")) {
            do_netbench(a, b);
            used = 3;
        } else if (!strcmp(cmd, "httpbench")) {
            do_httpbench(a, b, i + 3 < argc ? argv[i + 3] : "8192");
            used = 4;
        } else if (!strcmp(cmd, "wlan")) {
            do_wlan();
        } else if (!strcmp(cmd, "reboot")) {
            reboot = true;
        } else {
            printf("unknown command %s\n", cmd);
        }
        i += used;
    }
    printf("sdtool: done\n");
    fflush(stdout);
    if (reboot) {
        printf("rebooting\n");
        fflush(stdout);
        svcSleepThread(500000000);
        spsmInitialize();
        spsmShutdown(true);
    }
    socketExit();
    return 0;
}
