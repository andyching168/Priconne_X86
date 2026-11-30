// SPDX-License-Identifier: MIT
// Remote SD card access over nxlink, so the dev loop never needs the card pulled:
//   switch/sdtool.sh ls    sdmc:/atmosphere/crash_reports
//   switch/sdtool.sh cat   sdmc:/atmosphere/contents/430000000000000B/config.cfg
//   switch/sdtool.sh write sdmc:/path "text"          (replaces the file; \n in the text is a newline)
//   switch/sdtool.sh rm    sdmc:/path
//   switch/sdtool.sh mkdir sdmc:/path
//   switch/sdtool.sh reboot                           (reboots the console, e.g. to restart sysmodules)
// Several commands can be chained with ';' as separate arguments. Output goes back through nxlink.
#include <switch.h>

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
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
    socketInitializeDefault();
    nxlinkStdio();
    bool reboot = false;
    // argv[0] is the NRO's path; commands follow, separated by ";"
    for (int i = 1; i < argc;) {
        const char* cmd = argv[i];
        const char* a = i + 1 < argc ? argv[i + 1] : "";
        const char* b = i + 2 < argc ? argv[i + 2] : "";
        int used = 1;
        if (!strcmp(cmd, ";")) {
        } else if (!strcmp(cmd, "ls")) {
            do_ls(a);
            used = 2;
        } else if (!strcmp(cmd, "cat")) {
            do_cat(a);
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
        } else if (!strcmp(cmd, "recv")) {
            do_recv(a, b);
            used = 3;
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
