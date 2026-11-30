// SPDX-License-Identifier: MIT
// M5a: bionic networking (BSD sockets, DNS, poll/select, inet_*) over Horizon libnx bsd.
// Translates Linux AArch64 ABI (AF_INET6, SOL_SOCKET, SO_*, MSG_*, struct sockaddr, struct addrinfo)
// to libnx's BSD ABI.
#include "bionic_internal.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

// ---- Linux AArch64 constants ----

enum {
    L_AF_UNSPEC = 0,
    L_AF_UNIX   = 1,
    L_AF_INET   = 2,
    L_AF_INET6  = 10,
};

enum {
    L_SOCK_STREAM   = 1,
    L_SOCK_DGRAM    = 2,
    L_SOCK_RAW      = 3,
    L_SOCK_NONBLOCK = 0x800,
    L_SOCK_CLOEXEC  = 0x80000,
};

enum {
    L_SOL_SOCKET = 1,
    L_IPPROTO_IP = 0,
    L_IPPROTO_TCP = 6,
    L_IPPROTO_IPV6 = 41,
};

enum {
    L_SO_REUSEADDR = 2,
    L_SO_TYPE      = 3,
    L_SO_ERROR     = 4,
    L_SO_DONTROUTE = 5,
    L_SO_BROADCAST = 6,
    L_SO_SNDBUF    = 7,
    L_SO_RCVBUF    = 8,
    L_SO_KEEPALIVE = 9,
    L_SO_OOBINLINE = 10,
    L_SO_LINGER    = 13,
    L_SO_REUSEPORT = 15,
    L_SO_RCVTIMEO  = 20,
    L_SO_SNDTIMEO  = 21,
};

enum {
    L_MSG_OOB      = 0x01,
    L_MSG_PEEK     = 0x02,
    L_MSG_DONTWAIT = 0x40,
    L_MSG_WAITALL  = 0x100,
    L_MSG_NOSIGNAL = 0x4000,
};

// ---- helpers: family / sockaddr / flags ----

static int af_to_host(int af) {
    switch (af) {
        case L_AF_UNSPEC: return AF_UNSPEC;
        case L_AF_INET:   return AF_INET;
        case L_AF_INET6:  return AF_INET6;
        default:          return -1;
    }
}

static int af_to_linux(int af) {
    switch (af) {
        case AF_UNSPEC: return L_AF_UNSPEC;
        case AF_INET:   return L_AF_INET;
        case AF_INET6:  return L_AF_INET6;
        default:        return af;
    }
}

static int msg_flags_to_host(int lf) {
    int hf = 0;
    if (lf & L_MSG_OOB)      hf |= MSG_OOB;
    if (lf & L_MSG_PEEK)     hf |= MSG_PEEK;
    if (lf & L_MSG_DONTWAIT) hf |= MSG_DONTWAIT;
    if (lf & L_MSG_WAITALL)  hf |= MSG_WAITALL;
    // MSG_NOSIGNAL is a no-op on Horizon (no SIGPIPE)
    return hf;
}

// Linux sockaddr: uint16_t sa_family; char sa_data[...];
// libnx BSD sockaddr: uint8_t sa_len; uint8_t sa_family; char sa_data[...];
static bool sockaddr_to_host(const void* lsa, socklen_t llen, struct sockaddr_storage* out, socklen_t* out_len) {
    if (!lsa || llen < 2) return false;
    uint16_t lfam = 0;
    memcpy(&lfam, lsa, 2);
    int hfam = af_to_host((int)lfam);
    if (hfam < 0) return false;

    memset(out, 0, sizeof *out);
    socklen_t copy = llen < (socklen_t)sizeof(*out) ? llen : (socklen_t)sizeof(*out);
    memcpy(out, lsa, copy);
    struct sockaddr* sa = (struct sockaddr*)out;
    sa->sa_len = (unsigned char)copy;
    sa->sa_family = (sa_family_t)hfam;
    *out_len = copy;
    return true;
}

static void sockaddr_to_linux(const struct sockaddr* hsa, socklen_t hlen, void* out, socklen_t* out_len) {
    if (!hsa || !out || !out_len || *out_len < 2) return;
    socklen_t avail = *out_len;
    socklen_t copy = hlen < avail ? hlen : avail;
    memcpy(out, hsa, copy);
    uint16_t lfam = (uint16_t)af_to_linux((int)hsa->sa_family);
    memcpy(out, &lfam, 2);
    *out_len = hlen;
}

// ---- socket syscalls ----

static int b_socket(int domain, int type, int protocol) {
    int hdom = af_to_host(domain);
    if (hdom < 0) return berr(L_EAFNOSUPPORT);
    int nonblock = (type & L_SOCK_NONBLOCK) != 0;
    int htype = type & 0xf;
    int fd = socket(hdom, htype, protocol);
    if (fd < 0) {
        if (domain == L_AF_INET) {
            BLOG("b_net: socket(AF_INET, type=0x%x, proto=%d) FAILED errno=%d\n", type, protocol, errno);
        }
        return berr_host(errno);
    }
    if (nonblock) {
        int fl = fcntl(fd, F_GETFL, 0);
        if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    }
    return fd;
}

// Loopback TCP pair used to emulate socketpair() and pipe()/pipe2() on Horizon.
static int make_loopback_pair(int sv[2], int nonblock) {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return berr_host(errno);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_len = sizeof addr;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;

    if (bind(srv, (struct sockaddr*)&addr, sizeof addr) != 0 || listen(srv, 1) != 0) {
        int e = errno;
        close(srv);
        return berr_host(e);
    }
    socklen_t alen = sizeof addr;
    if (getsockname(srv, (struct sockaddr*)&addr, &alen) != 0) {
        int e = errno;
        close(srv);
        return berr_host(e);
    }

    int c = socket(AF_INET, SOCK_STREAM, 0);
    if (c < 0) {
        int e = errno;
        close(srv);
        return berr_host(e);
    }
    if (connect(c, (struct sockaddr*)&addr, sizeof addr) != 0) {
        int e = errno;
        close(c);
        close(srv);
        return berr_host(e);
    }
    int a = accept(srv, NULL, NULL);
    int e = errno;
    close(srv);
    if (a < 0) {
        close(c);
        return berr_host(e);
    }

    if (nonblock) {
        int fl = fcntl(a, F_GETFL, 0);
        if (fl >= 0) fcntl(a, F_SETFL, fl | O_NONBLOCK);
        fl = fcntl(c, F_GETFL, 0);
        if (fl >= 0) fcntl(c, F_SETFL, fl | O_NONBLOCK);
    }
    sv[0] = a;
    sv[1] = c;
    return 0;
}

static int b_socketpair(int domain, int type, int protocol, int sv[2]) {
    (void)domain; (void)protocol;
    if (!sv) return berr(L_EFAULT);
    return make_loopback_pair(sv, (type & L_SOCK_NONBLOCK) != 0);
}

static int b_pipe2(int fds[2], int flags) {
    if (!fds) return berr(L_EFAULT);
    return make_loopback_pair(fds, (flags & L_SOCK_NONBLOCK) != 0);
}

static int b_pipe(int fds[2]) {
    return b_pipe2(fds, 0);
}

static int b_connect(int fd, const void* addr, socklen_t addrlen) {
    struct sockaddr_storage ss;
    socklen_t hlen = 0;
    if (!sockaddr_to_host(addr, addrlen, &ss, &hlen)) return berr(L_EAFNOSUPPORT);
    int r = connect(fd, (const struct sockaddr*)&ss, hlen);
    if (r != 0) {
        int e = errno;
        if (e != EINPROGRESS && e != EAGAIN && e != EWOULDBLOCK) {
            BLOG("b_net: connect(fd=%d) FAILED errno=%d\n", fd, e);
        }
        return berr_host(e);
    }
    return 0;
}

static int b_bind(int fd, const void* addr, socklen_t addrlen) {
    struct sockaddr_storage ss;
    socklen_t hlen = 0;
    if (!sockaddr_to_host(addr, addrlen, &ss, &hlen)) return berr(L_EAFNOSUPPORT);
    int r = bind(fd, (const struct sockaddr*)&ss, hlen);
    return r == 0 ? 0 : berr_host(errno);
}

static int b_listen(int fd, int backlog) {
    int r = listen(fd, backlog);
    return r == 0 ? 0 : berr_host(errno);
}

static int b_accept4(int fd, void* addr, socklen_t* addrlen, int flags) {
    struct sockaddr_storage ss;
    socklen_t hlen = sizeof ss;
    int cfd = accept(fd, addr ? (struct sockaddr*)&ss : NULL, addr ? &hlen : NULL);
    if (cfd < 0) return berr_host(errno);
    if (addr && addrlen) sockaddr_to_linux((const struct sockaddr*)&ss, hlen, addr, addrlen);
    if (flags & L_SOCK_NONBLOCK) {
        int fl = fcntl(cfd, F_GETFL, 0);
        if (fl >= 0) fcntl(cfd, F_SETFL, fl | O_NONBLOCK);
    }
    return cfd;
}

static int b_accept(int fd, void* addr, socklen_t* addrlen) {
    return b_accept4(fd, addr, addrlen, 0);
}

static ssize_t b_send(int fd, const void* buf, size_t len, int flags) {
    ssize_t r = send(fd, buf, len, msg_flags_to_host(flags));
    return r >= 0 ? r : berr_host(errno);
}

static ssize_t b_sendto(int fd, const void* buf, size_t len, int flags, const void* dest, socklen_t dest_len) {
    if (!dest || dest_len == 0) return b_send(fd, buf, len, flags);
    struct sockaddr_storage ss;
    socklen_t hlen = 0;
    if (!sockaddr_to_host(dest, dest_len, &ss, &hlen)) return berr(L_EAFNOSUPPORT);
    ssize_t r = sendto(fd, buf, len, msg_flags_to_host(flags), (const struct sockaddr*)&ss, hlen);
    return r >= 0 ? r : berr_host(errno);
}

uint64_t g_bionic_net_rx = 0;

static ssize_t b_recv(int fd, void* buf, size_t len, int flags) {
    ssize_t r = recv(fd, buf, len, msg_flags_to_host(flags));
    if (r > 0) __atomic_fetch_add(&g_bionic_net_rx, (uint64_t)r, __ATOMIC_RELAXED);
    return r >= 0 ? r : berr_host(errno);
}

static ssize_t b_recvfrom(int fd, void* buf, size_t len, int flags, void* src, socklen_t* src_len) {
    if (!src || !src_len) return b_recv(fd, buf, len, flags);
    struct sockaddr_storage ss;
    socklen_t hlen = sizeof ss;
    ssize_t r = recvfrom(fd, buf, len, msg_flags_to_host(flags), (struct sockaddr*)&ss, &hlen);
    if (r < 0) return berr_host(errno);
    sockaddr_to_linux((const struct sockaddr*)&ss, hlen, src, src_len);
    return r;
}

// Linux AArch64 struct msghdr
typedef struct {
    void*         msg_name;
    socklen_t     msg_namelen;
    uint32_t      _pad0;
    struct iovec* msg_iov;
    size_t        msg_iovlen;
    void*         msg_control;
    size_t        msg_controllen;
    int           msg_flags;
    int           _pad1;
} LMsghdr;

static ssize_t b_sendmsg(int fd, const LMsghdr* msg, int flags) {
    if (!msg) return berr(L_EINVAL);
    size_t total = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) total += msg->msg_iov[i].iov_len;
    uint8_t* flat = (uint8_t*)malloc(total ? total : 1);
    if (!flat) return berr(L_ENOMEM);
    size_t off = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) {
        memcpy(flat + off, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
        off += msg->msg_iov[i].iov_len;
    }
    ssize_t r = msg->msg_name
                    ? b_sendto(fd, flat, total, flags, msg->msg_name, msg->msg_namelen)
                    : b_send(fd, flat, total, flags);
    free(flat);
    return r;
}

static ssize_t b_recvmsg(int fd, LMsghdr* msg, int flags) {
    if (!msg) return berr(L_EINVAL);
    size_t total = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) total += msg->msg_iov[i].iov_len;
    uint8_t* flat = (uint8_t*)malloc(total ? total : 1);
    if (!flat) return berr(L_ENOMEM);
    socklen_t nlen = msg->msg_namelen;
    ssize_t r = msg->msg_name
                    ? b_recvfrom(fd, flat, total, flags, msg->msg_name, &nlen)
                    : b_recv(fd, flat, total, flags);
    if (r >= 0) {
        if (msg->msg_name) msg->msg_namelen = nlen;
        size_t rem = (size_t)r, off = 0;
        for (size_t i = 0; i < msg->msg_iovlen && rem > 0; i++) {
            size_t n = msg->msg_iov[i].iov_len < rem ? msg->msg_iov[i].iov_len : rem;
            memcpy(msg->msg_iov[i].iov_base, flat + off, n);
            off += n;
            rem -= n;
        }
        msg->msg_flags = 0;
    }
    free(flat);
    return r;
}

static bool map_sockopt(int llevel, int lopt, int* hlevel, int* hopt) {
    if (llevel == L_SOL_SOCKET) {
        *hlevel = SOL_SOCKET;
        switch (lopt) {
            case L_SO_REUSEADDR: *hopt = SO_REUSEADDR; return true;
            case L_SO_TYPE:      *hopt = SO_TYPE; return true;
            case L_SO_ERROR:     *hopt = SO_ERROR; return true;
            case L_SO_DONTROUTE: *hopt = SO_DONTROUTE; return true;
            case L_SO_BROADCAST: *hopt = SO_BROADCAST; return true;
            case L_SO_SNDBUF:    *hopt = SO_SNDBUF; return true;
            case L_SO_RCVBUF:    *hopt = SO_RCVBUF; return true;
            case L_SO_KEEPALIVE: *hopt = SO_KEEPALIVE; return true;
            case L_SO_OOBINLINE: *hopt = SO_OOBINLINE; return true;
            case L_SO_LINGER:    *hopt = SO_LINGER; return true;
            case L_SO_RCVTIMEO:  *hopt = SO_RCVTIMEO; return true;
            case L_SO_SNDTIMEO:  *hopt = SO_SNDTIMEO; return true;
            default: return false;
        }
    }
    if (llevel == L_IPPROTO_TCP) {
        *hlevel = IPPROTO_TCP;
        if (lopt == 1) { *hopt = TCP_NODELAY; return true; }
        return false;
    }
    return false;
}

static int b_setsockopt(int fd, int level, int optname, const void* optval, socklen_t optlen) {
    int hl = 0, ho = 0;
    if (!map_sockopt(level, optname, &hl, &ho)) return 0; // ignore unsupported options (e.g. TCP_KEEPIDLE/IPV6_V6ONLY)
    int r = setsockopt(fd, hl, ho, optval, optlen);
    if (r != 0) {
        BLOG("b_net: setsockopt(fd=%d, l=%d->%d, o=%d->%d, len=%u) -> errno=%d\n",
             fd, level, hl, optname, ho, (unsigned)optlen, errno);
        return berr_host(errno);
    }
    return 0;
}

static int b_getsockopt(int fd, int level, int optname, void* optval, socklen_t* optlen) {
    int hl = 0, ho = 0;
    if (!map_sockopt(level, optname, &hl, &ho)) {
        if (optval && optlen && *optlen >= 4) *(int*)optval = 0;
        return 0;
    }
    int r = getsockopt(fd, hl, ho, optval, optlen);
    if (r != 0) return berr_host(errno);
    if (level == L_SOL_SOCKET && optname == L_SO_ERROR && optval && optlen && *optlen >= 4) {
        int err = *(int*)optval;
        if (err) BLOG("b_net: getsockopt(fd=%d, SO_ERROR) -> host_err=%d\n", fd, err);
        *(int*)optval = err ? bionic_errno_to_linux(err) : 0;
    }
    return 0;
}

static int b_getsockname(int fd, void* addr, socklen_t* addrlen) {
    struct sockaddr_storage ss;
    socklen_t hlen = sizeof ss;
    int r = getsockname(fd, (struct sockaddr*)&ss, &hlen);
    if (r != 0) return berr_host(errno);
    sockaddr_to_linux((const struct sockaddr*)&ss, hlen, addr, addrlen);
    return 0;
}

static int b_getpeername(int fd, void* addr, socklen_t* addrlen) {
    struct sockaddr_storage ss;
    socklen_t hlen = sizeof ss;
    int r = getpeername(fd, (struct sockaddr*)&ss, &hlen);
    if (r != 0) return berr_host(errno);
    sockaddr_to_linux((const struct sockaddr*)&ss, hlen, addr, addrlen);
    return 0;
}

static int b_shutdown(int fd, int how) {
    int r = shutdown(fd, how);
    return r == 0 ? 0 : berr_host(errno);
}

// ---- DNS: getaddrinfo / freeaddrinfo / getnameinfo / gethostbyname ----

// Android bionic LP64 struct addrinfo (BSD order: ai_canonname is BEFORE ai_addr!)
typedef struct BAddrinfo {
    int               ai_flags;
    int               ai_family;
    int               ai_socktype;
    int               ai_protocol;
    socklen_t         ai_addrlen;
    uint32_t          _pad;
    char*             ai_canonname;
    void*             ai_addr;
    struct BAddrinfo* ai_next;
} BAddrinfo;

static int b_getaddrinfo(const char* node, const char* service, const BAddrinfo* hints, BAddrinfo** res) {
    if (!res) return -11; // EAI_SYSTEM
    *res = NULL;

    struct addrinfo h;
    memset(&h, 0, sizeof h);
    if (hints) {
        h.ai_flags = hints->ai_flags;
        // Prefer IPv4 on Horizon (libnx bsd IPv6 support is limited)
        if (hints->ai_family == L_AF_INET6) {
            return -5; // EAI_NONAME
        }
        h.ai_family = (hints->ai_family == L_AF_UNSPEC) ? AF_INET : af_to_host(hints->ai_family);
        if (h.ai_family < 0) h.ai_family = AF_INET;
        h.ai_socktype = hints->ai_socktype;
        h.ai_protocol = hints->ai_protocol;
    } else {
        h.ai_family = AF_INET;
    }

    struct addrinfo* hres = NULL;
    int rc = getaddrinfo(node, service, &h, &hres);
    if (rc != 0 || !hres) {
        BLOG("b_net: getaddrinfo(%s, %s) FAILED rc=%d\n", node ? node : "(null)", service ? service : "(null)", rc);
        return rc ? rc : -2;
    }

    BAddrinfo* head = NULL;
    BAddrinfo** tail = &head;
    for (struct addrinfo* cur = hres; cur; cur = cur->ai_next) {
        if (cur->ai_family != AF_INET) continue;
        BAddrinfo* b = (BAddrinfo*)calloc(1, sizeof *b);
        if (!b) break;
        b->ai_flags = cur->ai_flags;
        b->ai_family = af_to_linux(cur->ai_family);
        b->ai_socktype = cur->ai_socktype;
        b->ai_protocol = cur->ai_protocol;
        b->ai_addrlen = cur->ai_addrlen;
        if (cur->ai_addr && cur->ai_addrlen > 0) {
            b->ai_addr = calloc(1, cur->ai_addrlen);
            socklen_t out_len = cur->ai_addrlen;
            sockaddr_to_linux(cur->ai_addr, cur->ai_addrlen, b->ai_addr, &out_len);
            // libnx getaddrinfo may leave ai_addr->sa_family unset; always stamp cur->ai_family
            uint16_t lfam = (uint16_t)af_to_linux(cur->ai_family);
            memcpy(b->ai_addr, &lfam, 2);
        }
        if (cur->ai_canonname) b->ai_canonname = strdup(cur->ai_canonname);
        *tail = b;
        tail = &b->ai_next;
    }
    freeaddrinfo(hres);

    if (!head) return -2; // EAI_NONAME
    *res = head;
    return 0;
}

static void b_freeaddrinfo(BAddrinfo* ai) {
    while (ai) {
        BAddrinfo* next = ai->ai_next;
        free(ai->ai_addr);
        free(ai->ai_canonname);
        free(ai);
        ai = next;
    }
}

static const char* b_gai_strerror(int err) {
    return gai_strerror(err);
}

static int b_getnameinfo(const void* sa, socklen_t salen, char* host, socklen_t hostlen,
                         char* serv, socklen_t servlen, int flags) {
    struct sockaddr_storage ss;
    socklen_t hlen = 0;
    if (!sockaddr_to_host(sa, salen, &ss, &hlen)) return -6; // EAI_FAMILY
    return getnameinfo((const struct sockaddr*)&ss, hlen, host, hostlen, serv, servlen, flags);
}

static struct hostent* b_gethostbyname(const char* name) {
    return gethostbyname(name);
}

static struct hostent* b_gethostbyaddr(const void* addr, socklen_t len, int type) {
    int htype = af_to_host(type);
    if (htype < 0) return NULL;
    return gethostbyaddr(addr, len, htype);
}

// ---- inet_* & interface helpers ----

static int b_inet_pton(int af, const char* src, void* dst) {
    int haf = af_to_host(af);
    if (haf < 0) {
        berr(L_EAFNOSUPPORT);
        return -1;
    }
    return inet_pton(haf, src, dst);
}

static const char* b_inet_ntop(int af, const void* src, char* dst, socklen_t size) {
    int haf = af_to_host(af);
    if (haf < 0) {
        berr(L_EAFNOSUPPORT);
        return NULL;
    }
    return inet_ntop(haf, src, dst, size);
}

static uint32_t b_inet_addr(const char* cp) {
    return (uint32_t)inet_addr(cp);
}

static int b_inet_aton(const char* cp, struct in_addr* inp) {
    return inet_aton(cp, inp);
}

static unsigned int b_if_nametoindex(const char* name) { (void)name; return 0; }
static int b_getifaddrs(void** ifap) {
    if (ifap) *ifap = NULL;
    return berr(L_ENOSYS);
}
static void b_freeifaddrs(void* ifa) { (void)ifa; }

// ---- poll & select ----

// Linux POLL* bits match POSIX/FreeBSD (POLLIN=1, POLLPRI=2, POLLOUT=4, POLLERR=8, POLLHUP=16, POLLNVAL=32)
static int b_poll(struct pollfd* fds, nfds_t nfds, int timeout) {
    if (!fds || nfds == 0) {
        if (timeout > 0) svcSleepThread((s64)timeout * 1000000ll);
        return 0;
    }
    int r = poll(fds, nfds, timeout);
    return r >= 0 ? r : berr_host(errno);
}

// Linux/bionic fd_set is 1024 bits (uint64_t[16]), whereas newlib/libnx FD_SETSIZE is only 64!
// Emulate b_select() over poll() so sockets with fd >= 64 (e.g. bulk asset downloader) work cleanly.
typedef struct {
    uint64_t bits[16];
} LFdSet;

static inline bool lfd_isset(const LFdSet* s, int fd) {
    return s && fd >= 0 && fd < 1024 && ((s->bits[fd / 64] & (1ull << (fd % 64))) != 0);
}
static inline void lfd_set(LFdSet* s, int fd) {
    if (s && fd >= 0 && fd < 1024) s->bits[fd / 64] |= (1ull << (fd % 64));
}

static int b_select(int nfds, LFdSet* rfds, LFdSet* wfds, LFdSet* efds, struct timeval* tv) {
    if (nfds < 0) return berr(L_EINVAL);
    if (nfds > 1024) nfds = 1024;

    int timeout_ms = -1;
    if (tv) {
        if (tv->tv_sec < 0 || tv->tv_usec < 0) return berr(L_EINVAL);
        int64_t ms = (int64_t)tv->tv_sec * 1000 + (tv->tv_usec + 999) / 1000;
        timeout_ms = (ms > 0x7fffffff) ? 0x7fffffff : (int)ms;
    }

    struct pollfd pfds[128];
    nfds_t count = 0;
    for (int fd = 0; fd < nfds && count < 128; fd++) {
        short ev = 0;
        if (lfd_isset(rfds, fd)) ev |= POLLIN;
        if (lfd_isset(wfds, fd)) ev |= POLLOUT;
        if (lfd_isset(efds, fd)) ev |= POLLPRI;
        if (ev) {
            pfds[count].fd = fd;
            pfds[count].events = ev;
            pfds[count].revents = 0;
            count++;
        }
    }

    if (count == 0) {
        if (timeout_ms > 0) svcSleepThread((s64)timeout_ms * 1000000ll);
        return 0;
    }

    int r = poll(pfds, count, timeout_ms);
    if (r < 0) return berr_host(errno);

    if (rfds) memset(rfds, 0, sizeof *rfds);
    if (wfds) memset(wfds, 0, sizeof *wfds);
    if (efds) memset(efds, 0, sizeof *efds);

    int ready = 0;
    for (nfds_t i = 0; i < count; i++) {
        short rev = pfds[i].revents;
        if (!rev) continue;
        if (rfds && (pfds[i].events & POLLIN) && (rev & (POLLIN | POLLHUP | POLLERR))) {
            lfd_set(rfds, pfds[i].fd);
            ready++;
        }
        if (wfds && (pfds[i].events & POLLOUT) && (rev & (POLLOUT | POLLHUP | POLLERR))) {
            lfd_set(wfds, pfds[i].fd);
            ready++;
        }
        if (efds && (pfds[i].events & POLLPRI) && (rev & (POLLPRI | POLLERR | POLLNVAL))) {
            lfd_set(efds, pfds[i].fd);
            ready++;
        }
    }
    return ready;
}

#define F(name) {#name, (void*)b_##name}
const SoSymbol b_net_symbols[] = {
    F(socket), F(socketpair), F(pipe), F(pipe2), F(connect), F(bind), F(listen), F(accept), F(accept4),
    F(send), F(sendto), F(sendmsg), F(recv), F(recvfrom), F(recvmsg),
    F(setsockopt), F(getsockopt), F(getsockname), F(getpeername), F(shutdown),
    F(getaddrinfo), F(freeaddrinfo), F(gai_strerror), F(getnameinfo),
    F(gethostbyname), F(gethostbyaddr),
    F(inet_pton), F(inet_ntop), F(inet_addr), F(inet_aton),
    F(if_nametoindex), F(getifaddrs), F(freeifaddrs),
    F(poll), F(select),
    {NULL, NULL},
};
