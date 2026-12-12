//
// Created by Xomagat on 12.12.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <signal.h>
#include <limits.h>

#include "../alloc.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#endif

#define FAB_RBUF 4096

extern "C" void* fab_list_new_string();
extern "C" void  fab_list_addend_string(void* l, const char* v);
extern "C" int   fab_list_length_string(void* l);
extern "C" const char* fab_list_get_string(void* l, int i);

static inline const char* S(const char* s) { return s ? s : ""; }

// Last error of the calling thread.
static thread_local char g_err[256] = "";
static thread_local int  g_code = 0;

static void clear_err()
{
    g_err[0] = '\0';
    g_code = 0;
}

static void set_err_msg(const char* msg)
{
    g_code = 0;
    snprintf(g_err, sizeof g_err, "%s", msg ? msg : "");
}

#ifdef _WIN32
static const char* os_err_text(int code, char* buf, size_t n)
{
    DWORD len = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                               nullptr, (DWORD)code,
                               MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                               buf, (DWORD)n, nullptr);
    if (len == 0)
        snprintf(buf, n, "winsock error %d", code);
    else
        while (len > 0 && (buf[len - 1] == '\r' || buf[len - 1] == '\n' || buf[len - 1] == ' '))
            buf[--len] = '\0';
    return buf;
}
#else
static const char* os_err_text(int code, char* buf, size_t n)
{
    snprintf(buf, n, "%s", strerror(code));
    return buf;
}
#endif

static void set_err(const char* what, int code)
{
    char msg[200];
    g_code = code;
    os_err_text(code, msg, sizeof msg);
    snprintf(g_err, sizeof g_err, "%s: %s", what ? what : "error", msg);
}

// ---------------------------------------------------------------------------
// Platform layer
// ---------------------------------------------------------------------------

#ifdef _WIN32
typedef SOCKET fab_fd_t;
typedef int    fab_socklen_t;
static const fab_fd_t FAB_BAD_FD = INVALID_SOCKET;

static HMODULE g_ws = nullptr;
static int     g_ws_state = 0;  // 0 = not started, 1 = ready, -1 = failed

#define FAB_WINSOCK_FUNCS(X)                 \
    X(WSAStartup) X(WSACleanup) X(WSAGetLastError) \
    X(socket) X(closesocket) X(bind) X(listen) X(accept) X(connect) \
    X(send) X(recv) X(sendto) X(recvfrom) X(getsockopt) X(setsockopt) \
    X(getsockname) X(getpeername) X(ioctlsocket) X(select) X(shutdown) \
    X(getaddrinfo) X(freeaddrinfo) X(getnameinfo) X(gethostname) X(ntohs)

#define FAB_WS_DECL(n) static decltype(&::n) p_##n = nullptr;
FAB_WINSOCK_FUNCS(FAB_WS_DECL)
#undef FAB_WS_DECL

static bool ws_load()
{
    if (g_ws_state == 1) return true;
    if (g_ws_state == -1) return false;

    if (!g_ws)
    {
        g_ws = LoadLibraryA("ws2_32.dll");
        if (!g_ws)
        {
            set_err("cannot load ws2_32.dll", (int)GetLastError());
            g_ws_state = -1;
            return false;
        }

#define FAB_WS_LOAD(n)                                                        \
        p_##n = (decltype(&::n))GetProcAddress(g_ws, #n);                     \
        if (!p_##n)                                                           \
        {                                                                     \
            set_err_msg("cannot load ws2_32.dll: missing " #n);               \
            g_ws_state = -1;                                                  \
            return false;                                                     \
        }
        FAB_WINSOCK_FUNCS(FAB_WS_LOAD)
#undef FAB_WS_LOAD
    }

    WSADATA wd;
    int rc = p_WSAStartup(MAKEWORD(2, 2), &wd);
    if (rc != 0)
    {
        set_err("WSAStartup", rc);
        g_ws_state = -1;
        return false;
    }
    g_ws_state = 1;
    return true;
}

static inline int os_last_error() { return (int)p_WSAGetLastError(); }
static inline int os_close(fab_fd_t fd) { return p_closesocket(fd); }

static inline fab_fd_t os_socket(int af, int type, int proto)
{
    return p_socket(af, type, proto);
}

static inline int os_bind(fab_fd_t fd, const struct sockaddr* sa, fab_socklen_t len)
{
    return p_bind(fd, sa, len);
}

static inline int os_listen(fab_fd_t fd, int backlog) { return p_listen(fd, backlog); }

static inline fab_fd_t os_accept(fab_fd_t fd)
{
    return p_accept(fd, nullptr, nullptr);
}

static inline int os_connect(fab_fd_t fd, const struct sockaddr* sa, fab_socklen_t len)
{
    return p_connect(fd, sa, len);
}

static inline int os_send(fab_fd_t fd, const char* buf, int len)
{
    return p_send(fd, buf, len, 0);
}

static inline int os_recv(fab_fd_t fd, char* buf, int len)
{
    return p_recv(fd, buf, len, 0);
}

static inline int os_sendto(fab_fd_t fd, const char* buf, int len,
                            const struct sockaddr* sa, fab_socklen_t slen)
{
    return p_sendto(fd, buf, len, 0, sa, slen);
}

static inline int os_recvfrom(fab_fd_t fd, char* buf, int len,
                              struct sockaddr* sa, fab_socklen_t* slen)
{
    return p_recvfrom(fd, buf, len, 0, sa, (int*)slen);
}

static inline int os_getsockopt(fab_fd_t fd, int level, int name, void* val, fab_socklen_t* len)
{
    return p_getsockopt(fd, level, name, (char*)val, (int*)len);
}

static inline int os_setsockopt(fab_fd_t fd, int level, int name, const void* val, fab_socklen_t len)
{
    return p_setsockopt(fd, level, name, (const char*)val, len);
}

static inline int os_getsockname(fab_fd_t fd, struct sockaddr* sa, fab_socklen_t* len)
{
    return p_getsockname(fd, sa, (int*)len);
}

static inline int os_getpeername(fab_fd_t fd, struct sockaddr* sa, fab_socklen_t* len)
{
    return p_getpeername(fd, sa, (int*)len);
}

static inline int os_select(fab_fd_t fd, fd_set* r, fd_set* w, fd_set* e, struct timeval* tv)
{
    return p_select((int)fd + 1, r, w, e, tv);
}

static inline int os_shutdown_both(fab_fd_t fd) { return p_shutdown(fd, SD_BOTH); }

static inline int os_getaddrinfo(const char* node, const char* service,
                                 const struct addrinfo* hints, struct addrinfo** res)
{
    return p_getaddrinfo(node, service, hints, res);
}

static inline void os_freeaddrinfo(struct addrinfo* res) { p_freeaddrinfo(res); }

static inline int os_getnameinfo(const struct sockaddr* sa, fab_socklen_t len,
                                 char* host, size_t hostlen, char* serv, size_t servlen, int flags)
{
    return p_getnameinfo(sa, len, host, (DWORD)hostlen, serv, (DWORD)servlen, flags);
}

static inline int os_gethostname(char* buf, int len) { return p_gethostname(buf, len); }

static inline unsigned short os_ntohs(unsigned short v) { return p_ntohs(v); }

static bool os_set_blocking(fab_fd_t fd, bool on)
{
    u_long mode = on ? 0 : 1;
    return p_ioctlsocket(fd, FIONBIO, &mode) == 0;
}

static bool os_set_timeouts(fab_fd_t fd, int ms)
{
    DWORD t = (DWORD)(ms < 0 ? 0 : ms);
    if (p_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char*)&t, sizeof t) != 0)
        return false;
    return p_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char*)&t, sizeof t) == 0;
}

static int is_intr(int e) { return e == WSAEINTR; }
static int is_timeout(int e) { return e == WSAETIMEDOUT || e == WSAEWOULDBLOCK; }
static int is_in_progress(int e) { return e == WSAEWOULDBLOCK; }

#else  // POSIX

typedef int fab_fd_t;
typedef socklen_t fab_socklen_t;
static const fab_fd_t FAB_BAD_FD = -1;

static bool ws_load() { return true; }

static inline int os_last_error() { return errno; }
static inline int os_close(fab_fd_t fd) { return ::close(fd); }

static inline fab_fd_t os_socket(int af, int type, int proto)
{
    return ::socket(af, type, proto);
}

static inline int os_bind(fab_fd_t fd, const struct sockaddr* sa, fab_socklen_t len)
{
    return ::bind(fd, sa, len);
}

static inline int os_listen(fab_fd_t fd, int backlog) { return ::listen(fd, backlog); }

static inline fab_fd_t os_accept(fab_fd_t fd)
{
    return ::accept(fd, nullptr, nullptr);
}

static inline int os_connect(fab_fd_t fd, const struct sockaddr* sa, fab_socklen_t len)
{
    return ::connect(fd, sa, len);
}

static inline int os_send(fab_fd_t fd, const char* buf, int len)
{
#ifdef MSG_NOSIGNAL
    return (int)::send(fd, buf, (size_t)len, MSG_NOSIGNAL);
#else
    return (int)::send(fd, buf, (size_t)len, 0);
#endif
}

static inline int os_recv(fab_fd_t fd, char* buf, int len)
{
    return (int)::recv(fd, buf, (size_t)len, 0);
}

static inline int os_sendto(fab_fd_t fd, const char* buf, int len,
                            const struct sockaddr* sa, fab_socklen_t slen)
{
    return (int)::sendto(fd, buf, (size_t)len, 0, sa, slen);
}

static inline int os_recvfrom(fab_fd_t fd, char* buf, int len,
                              struct sockaddr* sa, fab_socklen_t* slen)
{
    return (int)::recvfrom(fd, buf, (size_t)len, 0, sa, slen);
}

static inline int os_getsockopt(fab_fd_t fd, int level, int name, void* val, fab_socklen_t* len)
{
    return ::getsockopt(fd, level, name, val, len);
}

static inline int os_setsockopt(fab_fd_t fd, int level, int name, const void* val, fab_socklen_t len)
{
    return ::setsockopt(fd, level, name, val, len);
}

static inline int os_getsockname(fab_fd_t fd, struct sockaddr* sa, fab_socklen_t* len)
{
    return ::getsockname(fd, sa, len);
}

static inline int os_getpeername(fab_fd_t fd, struct sockaddr* sa, fab_socklen_t* len)
{
    return ::getpeername(fd, sa, len);
}

static inline int os_select(fab_fd_t fd, fd_set* r, fd_set* w, fd_set* e, struct timeval* tv)
{
    return ::select(fd + 1, r, w, e, tv);
}

static inline int os_shutdown_both(fab_fd_t fd) { return ::shutdown(fd, SHUT_RDWR); }

static inline int os_getaddrinfo(const char* node, const char* service,
                                 const struct addrinfo* hints, struct addrinfo** res)
{
    return ::getaddrinfo(node, service, hints, res);
}

static inline void os_freeaddrinfo(struct addrinfo* res) { ::freeaddrinfo(res); }

static inline int os_getnameinfo(const struct sockaddr* sa, fab_socklen_t len,
                                 char* host, size_t hostlen, char* serv, size_t servlen, int flags)
{
    return ::getnameinfo(sa, len, host, hostlen, serv, servlen, flags);
}

static inline int os_gethostname(char* buf, int len) { return ::gethostname(buf, (size_t)len); }

static inline unsigned short os_ntohs(unsigned short v) { return ntohs(v); }

static bool os_set_blocking(fab_fd_t fd, bool on)
{
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) return false;
    fl = on ? (fl & ~O_NONBLOCK) : (fl | O_NONBLOCK);
    return fcntl(fd, F_SETFL, fl) == 0;
}

static bool os_set_timeouts(fab_fd_t fd, int ms)
{
    struct timeval tv;
    tv.tv_sec  = (ms < 0 ? 0 : ms) / 1000;
    tv.tv_usec = ((ms < 0 ? 0 : ms) % 1000) * 1000;
    if (::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) != 0)
        return false;
    return ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv) == 0;
}

static int is_intr(int e) { return e == EINTR; }
static int is_timeout(int e)
{
    return e == EAGAIN || e == EWOULDBLOCK || e == ETIMEDOUT;
}
static int is_in_progress(int e) { return e == EINPROGRESS || e == EWOULDBLOCK; }

#endif

// ---------------------------------------------------------------------------
// Shared helpers
// ---------------------------------------------------------------------------

static bool ensure_net()
{
#ifndef _WIN32
    static bool sigpipe_done = false;
    if (!sigpipe_done)
    {
        signal(SIGPIPE, SIG_IGN);
        sigpipe_done = true;
    }
#endif
    return ws_load();
}

static char* out_n(const char* s, size_t n)
{
    char* r = (char*)bump_alloc(n + 1);
    if (!r) fab_oom();
    if (n) memcpy(r, s, n);
    r[n] = '\0';
    return r;
}

static char* out_s(const char* s) { return out_n(S(s), strlen(S(s))); }

static int resolve_service(const char* host, int port, int socktype, int family,
                           int flags, struct addrinfo** res)
{
    char service[16];
    snprintf(service, sizeof service, "%d", port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family   = family;
    hints.ai_socktype = socktype;
    hints.ai_flags    = flags;

    return os_getaddrinfo((host && *host) ? host : nullptr, service, &hints, res);
}

static bool numeric_host(const struct addrinfo* ai, char* buf, size_t cap)
{
    buf[0] = '\0';
    return os_getnameinfo(ai->ai_addr, (fab_socklen_t)ai->ai_addrlen,
                          buf, cap, nullptr, 0, NI_NUMERICHOST) == 0;
}

static bool format_addr(const struct sockaddr* sa, fab_socklen_t len, char* out, size_t cap)
{
    char host[256] = "";
    char serv[32]  = "";

    if (os_getnameinfo(sa, len, host, sizeof host, serv, sizeof serv,
                       NI_NUMERICHOST | NI_NUMERICSERV) != 0)
        return false;

    if (sa->sa_family == AF_INET6)
        snprintf(out, cap, "[%s]:%s", host, serv);
    else
        snprintf(out, cap, "%s:%s", host, serv);
    return true;
}

static int addr_port(const struct sockaddr* sa)
{
    if (sa->sa_family == AF_INET)
        return (int)os_ntohs(((const struct sockaddr_in*)sa)->sin_port);
    if (sa->sa_family == AF_INET6)
        return (int)os_ntohs(((const struct sockaddr_in6*)sa)->sin6_port);
    return -1;
}

struct FabSocket
{
    fab_fd_t fd;
    int      family;
    int      type;
    int      timeout_ms;
    bool     open;
    bool     eof;
    char     peer[256];
    char     rbuf[FAB_RBUF];
    int      rpos;
    int      rlen;
};

static FabSocket* sock_new(fab_fd_t fd, int type, int family)
{
    FabSocket* s = (FabSocket*)calloc(1, sizeof(FabSocket));
    if (!s) return nullptr;
    s->fd     = fd;
    s->family = family;
    s->type   = type;
    s->open   = (fd != FAB_BAD_FD);
    return s;
}

// A valid object with no descriptor: lets callers check is_open() instead of
// comparing with null (which FAB# does not allow).
static void* closed_socket()
{
    return sock_new(FAB_BAD_FD, 0, AF_INET);
}

static FabSocket* need(void* h)
{
    FabSocket* s = (FabSocket*)h;
    if (!s || !s->open || s->fd == FAB_BAD_FD)
    {
        set_err_msg("socket is closed");
        return nullptr;
    }
    return s;
}

// 1 = ready, 0 = timeout, -1 = error
static int wait_readable(FabSocket* s, int ms)
{
    if (ms <= 0) return 1;

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(s->fd, &rfds);

    struct timeval tv;
    tv.tv_sec  = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;

    int rc = os_select(s->fd, &rfds, nullptr, nullptr, &tv);
    if (rc == 0) return 0;
    if (rc < 0)
    {
        set_err("select", os_last_error());
        return -1;
    }
    return 1;
}

// 1 = data, 0 = EOF, -1 = error
static int sock_fill(FabSocket* s)
{
    if (s->rpos < s->rlen) return 1;

    for (;;)
    {
        int n = os_recv(s->fd, s->rbuf, FAB_RBUF);
        if (n > 0)
        {
            s->rpos = 0;
            s->rlen = n;
            return 1;
        }
        if (n == 0)
        {
            s->eof = true;
            return 0;
        }

        int e = os_last_error();
        if (is_intr(e)) continue;
        if (is_timeout(e)) set_err_msg("recv: timed out");
        else set_err("recv", e);
        return -1;
    }
}

static int connect_timeout(fab_fd_t fd, const struct sockaddr* sa,
                           fab_socklen_t len, int ms)
{
    if (ms <= 0)
        return os_connect(fd, sa, len) == 0 ? 0 : -1;

    if (!os_set_blocking(fd, false))
    {
        set_err("connect", os_last_error());
        return -1;
    }

    int rc = os_connect(fd, sa, len);
    if (rc == 0)
    {
        os_set_blocking(fd, true);
        return 0;
    }

    int e = os_last_error();
    if (!is_in_progress(e))
    {
        os_set_blocking(fd, true);
        set_err("connect", e);
        return -1;
    }

    fd_set wfds, efds;
    FD_ZERO(&wfds);
    FD_ZERO(&efds);
    FD_SET(fd, &wfds);
    FD_SET(fd, &efds);

    struct timeval tv;
    tv.tv_sec  = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;

    int sr = os_select(fd, nullptr, &wfds, &efds, &tv);
    if (sr == 0)
    {
        os_set_blocking(fd, true);
        set_err_msg("connect: timed out");
        return -1;
    }
    if (sr < 0)
    {
        e = os_last_error();
        os_set_blocking(fd, true);
        set_err("connect", e);
        return -1;
    }

    int err = 0;
    fab_socklen_t elen = (fab_socklen_t)sizeof err;
    if (os_getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) != 0)
    {
        e = os_last_error();
        os_set_blocking(fd, true);
        set_err("connect", e);
        return -1;
    }

    os_set_blocking(fd, true);

    if (err != 0)
    {
        set_err("connect", err);
        return -1;
    }
    return 0;
}

static void* tcp_connect_impl(const char* host, int port, int ms)
{
    clear_err();
    if (!ensure_net()) return nullptr;

    if (!host || !*host)
    {
        set_err_msg("connect: empty host");
        return nullptr;
    }
    if (port < 1 || port > 65535)
    {
        set_err_msg("connect: port must be 1..65535");
        return nullptr;
    }

    struct addrinfo* res = nullptr;
    int rc = resolve_service(host, port, SOCK_STREAM, AF_UNSPEC, 0, &res);
    if (rc != 0)
    {
        set_err("connect: resolve", rc);
        return nullptr;
    }

    int last = 0;
    for (struct addrinfo* ai = res; ai; ai = ai->ai_next)
    {
        fab_fd_t fd = os_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd == FAB_BAD_FD)
        {
            last = os_last_error();
            continue;
        }

        if (connect_timeout(fd, ai->ai_addr, (fab_socklen_t)ai->ai_addrlen, ms) != 0)
        {
            last = g_code;
            os_close(fd);
            continue;
        }

        FabSocket* s = sock_new(fd, SOCK_STREAM, ai->ai_family);
        os_freeaddrinfo(res);
        if (!s)
        {
            os_close(fd);
            set_err_msg("connect: out of memory");
            return nullptr;
        }
        clear_err();
        return s;
    }

    os_freeaddrinfo(res);
    if (!g_err[0]) set_err("connect", last);
    return nullptr;
}

static void* tcp_listen_impl(const char* host, int port, int backlog)
{
    clear_err();
    if (!ensure_net()) return nullptr;

    if (port < 1 || port > 65535)
    {
        set_err_msg("listen: port must be 1..65535");
        return nullptr;
    }
    if (backlog < 1) backlog = 1;
    if (backlog > 1024) backlog = 1024;

    int family = (host && *host) ? AF_UNSPEC : AF_INET;
    struct addrinfo* res = nullptr;
    int rc = resolve_service(host, port, SOCK_STREAM, family, AI_PASSIVE, &res);
    if (rc != 0)
    {
        set_err("listen: resolve", rc);
        return nullptr;
    }

    int last = 0;
    for (struct addrinfo* ai = res; ai; ai = ai->ai_next)
    {
        fab_fd_t fd = os_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd == FAB_BAD_FD)
        {
            last = os_last_error();
            continue;
        }

        int one = 1;
        os_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, (fab_socklen_t)sizeof one);

        if (os_bind(fd, ai->ai_addr, (fab_socklen_t)ai->ai_addrlen) != 0)
        {
            last = os_last_error();
            os_close(fd);
            continue;
        }

        if (os_listen(fd, backlog) != 0)
        {
            last = os_last_error();
            os_close(fd);
            continue;
        }

        FabSocket* s = sock_new(fd, SOCK_STREAM, ai->ai_family);
        os_freeaddrinfo(res);
        if (!s)
        {
            os_close(fd);
            set_err_msg("listen: out of memory");
            return nullptr;
        }
        clear_err();
        return s;
    }

    os_freeaddrinfo(res);
    if (!g_err[0]) set_err("listen", last);
    return nullptr;
}

// ---------------------------------------------------------------------------
// Library state
// ---------------------------------------------------------------------------

extern "C" bool fab_net_init()
{
    clear_err();
    return ensure_net();
}

extern "C" void fab_net_shutdown()
{
#ifdef _WIN32
    if (g_ws_state == 1)
    {
        p_WSACleanup();
        g_ws_state = 0;
    }
#endif
}

extern "C" bool fab_net_is_ready()
{
    clear_err();
    return ensure_net();
}

extern "C" const char* fab_net_last_error() { return g_err; }

extern "C" int fab_net_error_code() { return g_code; }

extern "C" void fab_net_clear_error() { clear_err(); }

// ---------------------------------------------------------------------------
// DNS
// ---------------------------------------------------------------------------

extern "C" const char* fab_net_resolve(const char* host)
{
    clear_err();
    if (!ensure_net()) return "";
    if (!host || !*host)
    {
        set_err_msg("resolve: empty host");
        return "";
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* res = nullptr;
    int rc = os_getaddrinfo(host, nullptr, &hints, &res);
    if (rc != 0)
    {
        set_err("resolve", rc);
        return "";
    }

    char buf[256] = "";
    for (struct addrinfo* ai = res; ai; ai = ai->ai_next)
        if (numeric_host(ai, buf, sizeof buf)) break;

    os_freeaddrinfo(res);
    if (!buf[0])
    {
        set_err_msg("resolve: no addresses");
        return "";
    }
    clear_err();
    return out_s(buf);
}

extern "C" void* fab_net_resolve_all(const char* host)
{
    clear_err();

    void* list = fab_list_new_string();
    if (!ensure_net()) return list;

    if (!host || !*host)
    {
        set_err_msg("resolve_all: empty host");
        return list;
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* res = nullptr;
    int rc = os_getaddrinfo(host, nullptr, &hints, &res);
    if (rc != 0)
    {
        set_err("resolve_all", rc);
        return list;
    }

    for (struct addrinfo* ai = res; ai; ai = ai->ai_next)
    {
        char buf[256] = "";
        if (!numeric_host(ai, buf, sizeof buf)) continue;

        bool seen = false;
        int n = fab_list_length_string(list);
        for (int i = 0; i < n; ++i)
        {
            const char* old = fab_list_get_string(list, i);
            if (old && strcmp(old, buf) == 0) { seen = true; break; }
        }
        if (!seen) fab_list_addend_string(list, out_s(buf));
    }

    os_freeaddrinfo(res);
    clear_err();
    return list;
}

extern "C" bool fab_net_is_ip(const char* text)
{
    clear_err();
    if (!ensure_net()) return false;
    if (!text || !*text) return false;

    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_flags  = AI_NUMERICHOST;

    struct addrinfo* res = nullptr;
    int rc = os_getaddrinfo(text, nullptr, &hints, &res);
    if (res) os_freeaddrinfo(res);

    if (rc != 0)
    {
        clear_err();
        return false;
    }
    clear_err();
    return true;
}

extern "C" const char* fab_net_hostname()
{
    clear_err();
    if (!ensure_net()) return "";

    char buf[256] = "";
    if (os_gethostname(buf, (int)sizeof buf) != 0)
    {
        set_err("hostname", os_last_error());
        return "";
    }
    buf[sizeof buf - 1] = '\0';
    clear_err();
    return out_s(buf);
}

// ---------------------------------------------------------------------------
// Creating sockets
// ---------------------------------------------------------------------------

extern "C" void* fab_net_tcp_connect(const char* host, int port)
{
    void* s = tcp_connect_impl(host, port, 0);
    return s ? s : closed_socket();
}

extern "C" void* fab_net_tcp_connect_timeout(const char* host, int port, int ms)
{
    void* s = tcp_connect_impl(host, port, ms);
    return s ? s : closed_socket();
}

extern "C" void* fab_net_tcp_listen_any(int port)
{
    void* s = tcp_listen_impl(nullptr, port, 128);
    return s ? s : closed_socket();
}

extern "C" void* fab_net_tcp_listen(const char* host, int port)
{
    void* s = tcp_listen_impl(host, port, 128);
    return s ? s : closed_socket();
}

extern "C" void* fab_net_tcp_listen_backlog(const char* host, int port, int backlog)
{
    void* s = tcp_listen_impl(host, port, backlog);
    return s ? s : closed_socket();
}

static void* udp_open_family(int family)
{
    clear_err();
    if (!ensure_net()) return nullptr;

    fab_fd_t fd = os_socket(family, SOCK_DGRAM, IPPROTO_UDP);
    if (fd == FAB_BAD_FD)
    {
        set_err("udp_open", os_last_error());
        return nullptr;
    }

    FabSocket* s = sock_new(fd, SOCK_DGRAM, family);
    if (!s)
    {
        os_close(fd);
        set_err_msg("udp_open: out of memory");
        return nullptr;
    }
    return s;
}

extern "C" void* fab_net_udp_open()
{
    void* s = udp_open_family(AF_INET);
    return s ? s : closed_socket();
}

extern "C" void* fab_net_udp_open6()
{
#ifdef AF_INET6
    void* s = udp_open_family(AF_INET6);
    return s ? s : closed_socket();
#else
    set_err_msg("udp_open6: IPv6 is not supported");
    return closed_socket();
#endif
}

// ---------------------------------------------------------------------------
// Socket state
// ---------------------------------------------------------------------------

extern "C" void fab_net_socket_free(void* h)
{
    if (!h) return;
    FabSocket* s = (FabSocket*)h;
    if (s->open && s->fd != FAB_BAD_FD) os_close(s->fd);
    s->open = false;
    s->fd = FAB_BAD_FD;
    free(s);
}

extern "C" void fab_net_socket_close(void* h)
{
    FabSocket* s = (FabSocket*)h;
    if (!s) return;
    if (s->open && s->fd != FAB_BAD_FD) os_close(s->fd);
    s->open = false;
    s->fd = FAB_BAD_FD;
}

extern "C" bool fab_net_socket_is_open(void* h)
{
    FabSocket* s = (FabSocket*)h;
    return s && s->open && s->fd != FAB_BAD_FD;
}

extern "C" bool fab_net_socket_eof(void* h)
{
    FabSocket* s = (FabSocket*)h;
    return s && s->eof;
}

extern "C" bool fab_net_socket_is_tcp(void* h)
{
    FabSocket* s = (FabSocket*)h;
    return s && s->type == SOCK_STREAM;
}

extern "C" bool fab_net_socket_is_udp(void* h)
{
    FabSocket* s = (FabSocket*)h;
    return s && s->type == SOCK_DGRAM;
}

extern "C" int fab_net_socket_fd(void* h)
{
    FabSocket* s = (FabSocket*)h;
    return s ? (int)s->fd : -1;
}

extern "C" const char* fab_net_socket_address(void* h)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return "";

    struct sockaddr_storage ss;
    fab_socklen_t len = (fab_socklen_t)sizeof ss;
    if (os_getsockname(s->fd, (struct sockaddr*)&ss, &len) != 0)
    {
        set_err("getsockname", os_last_error());
        return "";
    }

    char buf[256] = "";
    if (!format_addr((struct sockaddr*)&ss, len, buf, sizeof buf))
    {
        set_err_msg("cannot format local address");
        return "";
    }
    clear_err();
    return out_s(buf);
}

extern "C" int fab_net_socket_port(void* h)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return -1;

    struct sockaddr_storage ss;
    fab_socklen_t len = (fab_socklen_t)sizeof ss;
    if (os_getsockname(s->fd, (struct sockaddr*)&ss, &len) != 0)
    {
        set_err("getsockname", os_last_error());
        return -1;
    }
    clear_err();
    return addr_port((struct sockaddr*)&ss);
}

extern "C" const char* fab_net_socket_peer(void* h)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return "";

    struct sockaddr_storage ss;
    fab_socklen_t len = (fab_socklen_t)sizeof ss;
    if (os_getpeername(s->fd, (struct sockaddr*)&ss, &len) != 0)
    {
        set_err("getpeername", os_last_error());
        return "";
    }

    char buf[256] = "";
    if (!format_addr((struct sockaddr*)&ss, len, buf, sizeof buf))
    {
        set_err_msg("cannot format peer address");
        return "";
    }
    clear_err();
    return out_s(buf);
}

extern "C" const char* fab_net_socket_last_peer(void* h)
{
    FabSocket* s = (FabSocket*)h;
    if (!s) return "";
    return out_s(s->peer);
}

extern "C" bool fab_net_socket_set_timeout(void* h, int ms)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return false;

    if (!os_set_timeouts(s->fd, ms))
    {
        set_err("set_timeout", os_last_error());
        return false;
    }
    s->timeout_ms = ms < 0 ? 0 : ms;
    clear_err();
    return true;
}

extern "C" bool fab_net_socket_set_nodelay(void* h, bool on)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return false;

    int one = on ? 1 : 0;
    if (os_setsockopt(s->fd, IPPROTO_TCP, TCP_NODELAY, &one, (fab_socklen_t)sizeof one) != 0)
    {
        set_err("set_nodelay", os_last_error());
        return false;
    }
    clear_err();
    return true;
}

extern "C" bool fab_net_socket_set_reuse(void* h, bool on)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return false;

    int one = on ? 1 : 0;
    if (os_setsockopt(s->fd, SOL_SOCKET, SO_REUSEADDR, &one, (fab_socklen_t)sizeof one) != 0)
    {
        set_err("set_reuse", os_last_error());
        return false;
    }
    clear_err();
    return true;
}

extern "C" bool fab_net_socket_set_blocking(void* h, bool on)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return false;

    if (!os_set_blocking(s->fd, on))
    {
        set_err("set_blocking", os_last_error());
        return false;
    }
    clear_err();
    return true;
}

// ---------------------------------------------------------------------------
// TCP: bind, listen, accept, connect
// ---------------------------------------------------------------------------

extern "C" bool fab_net_socket_bind(void* h, const char* host, int port)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return false;

    if (port < 0 || port > 65535)
    {
        set_err_msg("bind: port must be 0..65535");
        return false;
    }

    struct addrinfo* res = nullptr;
    int rc = resolve_service(host, port, s->type, s->family, AI_PASSIVE, &res);
    if (rc != 0)
    {
        set_err("bind: resolve", rc);
        return false;
    }

    int last = 0;
    for (struct addrinfo* ai = res; ai; ai = ai->ai_next)
    {
        if (ai->ai_family != s->family) continue;
        if (os_bind(s->fd, ai->ai_addr, (fab_socklen_t)ai->ai_addrlen) == 0)
        {
            os_freeaddrinfo(res);
            clear_err();
            return true;
        }
        last = os_last_error();
    }

    os_freeaddrinfo(res);
    if (!g_err[0]) set_err("bind", last);
    return false;
}

extern "C" bool fab_net_socket_listen(void* h, int backlog)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return false;

    if (backlog < 1) backlog = 1;
    if (backlog > 1024) backlog = 1024;

    if (os_listen(s->fd, backlog) != 0)
    {
        set_err("listen", os_last_error());
        return false;
    }
    clear_err();
    return true;
}

extern "C" void* fab_net_socket_accept(void* h)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return closed_socket();

    for (;;)
    {
        int wr = wait_readable(s, s->timeout_ms);
        if (wr == 0)
        {
            set_err_msg("accept: timed out");
            return closed_socket();
        }
        if (wr < 0) return closed_socket();

        fab_fd_t fd = os_accept(s->fd);
        if (fd != FAB_BAD_FD)
        {
            FabSocket* c = sock_new(fd, s->type, s->family);
            if (!c)
            {
                os_close(fd);
                set_err_msg("accept: out of memory");
                return closed_socket();
            }

            struct sockaddr_storage ss;
            fab_socklen_t len = (fab_socklen_t)sizeof ss;
            if (os_getpeername(fd, (struct sockaddr*)&ss, &len) == 0)
                format_addr((struct sockaddr*)&ss, len, c->peer, sizeof c->peer);

            clear_err();
            return c;
        }

        int e = os_last_error();
        if (is_intr(e)) continue;
        if (is_timeout(e)) set_err_msg("accept: timed out");
        else set_err("accept", e);
        return closed_socket();
    }
}

extern "C" bool fab_net_socket_connect(void* h, const char* host, int port)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return false;

    if (!host || !*host)
    {
        set_err_msg("connect: empty host");
        return false;
    }
    if (port < 1 || port > 65535)
    {
        set_err_msg("connect: port must be 1..65535");
        return false;
    }

    struct addrinfo* res = nullptr;
    int rc = resolve_service(host, port, s->type, s->family, 0, &res);
    if (rc != 0)
    {
        set_err("connect: resolve", rc);
        return false;
    }

    int last = 0;
    for (struct addrinfo* ai = res; ai; ai = ai->ai_next)
    {
        if (ai->ai_family != s->family) continue;
        if (connect_timeout(s->fd, ai->ai_addr, (fab_socklen_t)ai->ai_addrlen,
                           s->timeout_ms) == 0)
        {
            os_freeaddrinfo(res);
            clear_err();
            return true;
        }
        last = g_code;
    }

    os_freeaddrinfo(res);
    if (!g_err[0]) set_err("connect", last);
    return false;
}

extern "C" void fab_net_socket_shutdown(void* h)
{
    FabSocket* s = (FabSocket*)h;
    if (!s || !s->open || s->fd == FAB_BAD_FD) return;
    os_shutdown_both(s->fd);
}

// ---------------------------------------------------------------------------
// TCP / UDP data
// ---------------------------------------------------------------------------

extern "C" int fab_net_socket_send(void* h, const char* data)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return -1;

    const char* p = S(data);
    size_t len = strlen(p);
    if (len == 0) return 0;
    if (len > (size_t)INT_MAX) len = (size_t)INT_MAX;

    for (;;)
    {
        int n = os_send(s->fd, p, (int)len);
        if (n >= 0)
        {
            clear_err();
            return n;
        }

        int e = os_last_error();
        if (is_intr(e)) continue;
        if (is_timeout(e)) set_err_msg("send: timed out");
        else set_err("send", e);
        return -1;
    }
}

extern "C" bool fab_net_socket_send_all(void* h, const char* data)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return false;

    const char* p = S(data);
    size_t left = strlen(p);

    while (left > 0)
    {
        int chunk = left > (size_t)INT_MAX ? INT_MAX : (int)left;
        int n = os_send(s->fd, p, chunk);
        if (n < 0)
        {
            int e = os_last_error();
            if (is_intr(e)) continue;
            if (is_timeout(e)) set_err_msg("send: timed out");
            else set_err("send", e);
            return false;
        }
        if (n == 0)
        {
            set_err_msg("send: connection closed");
            return false;
        }
        p += n;
        left -= (size_t)n;
    }

    clear_err();
    return true;
}

extern "C" int fab_net_socket_send_line(void* h, const char* data)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return -1;

    const char* p = S(data);
    size_t len = strlen(p);
    int sent = 0;

    while (len > 0)
    {
        int chunk = len > (size_t)INT_MAX ? INT_MAX : (int)len;
        int n = os_send(s->fd, p, chunk);
        if (n < 0)
        {
            int e = os_last_error();
            if (is_intr(e)) continue;
            if (is_timeout(e)) set_err_msg("send: timed out");
            else set_err("send", e);
            return -1;
        }
        if (n == 0)
        {
            set_err_msg("send: connection closed");
            return -1;
        }
        p += n;
        len -= (size_t)n;
        sent += n;
    }

    for (;;)
    {
        int n = os_send(s->fd, "\n", 1);
        if (n == 1)
        {
            clear_err();
            return sent + 1;
        }
        if (n < 0)
        {
            int e = os_last_error();
            if (is_intr(e)) continue;
            if (is_timeout(e)) set_err_msg("send: timed out");
            else set_err("send", e);
        }
        else
        {
            set_err_msg("send: connection closed");
        }
        return -1;
    }
}

extern "C" const char* fab_net_socket_recv(void* h, int max_bytes)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return "";

    if (max_bytes <= 0)
    {
        set_err_msg("recv: max_bytes must be positive");
        return "";
    }
    if (max_bytes > (INT_MAX - 1)) max_bytes = INT_MAX - 1;

    char* buf = (char*)bump_alloc((size_t)max_bytes + 1);
    if (!buf) fab_oom();

    int n;
    if (s->rpos < s->rlen)
    {
        n = s->rlen - s->rpos;
        if (n > max_bytes) n = max_bytes;
        memcpy(buf, s->rbuf + s->rpos, (size_t)n);
        s->rpos += n;
    }
    else
    {
        for (;;)
        {
            n = os_recv(s->fd, buf, max_bytes);
            if (n >= 0) break;

            int e = os_last_error();
            if (is_intr(e)) continue;
            if (is_timeout(e)) set_err_msg("recv: timed out");
            else set_err("recv", e);
            n = -1;
            break;
        }
    }

    if (n < 0)
    {
        buf[0] = '\0';
        return buf;
    }
    if (n == 0)
    {
        s->eof = true;
        buf[0] = '\0';
        return buf;
    }

    buf[n] = '\0';
    clear_err();
    return buf;
}

extern "C" const char* fab_net_socket_recv_line(void* h)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return "";

    size_t cap = 128;
    size_t len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf)
    {
        set_err_msg("recv_line: out of memory");
        return "";
    }

    for (;;)
    {
        if (s->rpos >= s->rlen)
        {
            int rc = sock_fill(s);
            if (rc <= 0) break;
        }

        char c = s->rbuf[s->rpos++];
        if (c == '\n') break;

        if (len + 1 >= cap)
        {
            size_t ncap = cap * 2;
            char* nb = (char*)realloc(buf, ncap);
            if (!nb)
            {
                free(buf);
                set_err_msg("recv_line: out of memory");
                return "";
            }
            buf = nb;
            cap = ncap;
        }
        buf[len++] = c;
    }

    if (len > 0 && buf[len - 1] == '\r') --len;
    char* out = out_n(buf, len);
    free(buf);
    return out;
}

extern "C" const char* fab_net_socket_recv_all(void* h)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return "";

    size_t cap = 1024;
    size_t len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf)
    {
        set_err_msg("recv_all: out of memory");
        return "";
    }

    for (;;)
    {
        int rc = sock_fill(s);
        if (rc <= 0) break;

        size_t avail = (size_t)(s->rlen - s->rpos);
        if (len + avail + 1 > cap)
        {
            size_t ncap = cap;
            while (len + avail + 1 > ncap) ncap *= 2;
            char* nb = (char*)realloc(buf, ncap);
            if (!nb)
            {
                free(buf);
                set_err_msg("recv_all: out of memory");
                return "";
            }
            buf = nb;
            cap = ncap;
        }

        memcpy(buf + len, s->rbuf + s->rpos, avail);
        len += avail;
        s->rpos = s->rlen;
    }

    char* out = out_n(buf, len);
    free(buf);
    return out;
}

extern "C" int fab_net_socket_send_to(void* h, const char* host, int port, const char* data)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return -1;
    if (!host || !*host)
    {
        set_err_msg("send_to: empty host");
        return -1;
    }
    if (port < 1 || port > 65535)
    {
        set_err_msg("send_to: port must be 1..65535");
        return -1;
    }

    const char* p = S(data);
    size_t len = strlen(p);
    if (len > (size_t)INT_MAX) len = (size_t)INT_MAX;

    struct addrinfo* res = nullptr;
    int rc = resolve_service(host, port, SOCK_DGRAM, s->family, 0, &res);
    if (rc != 0)
    {
        set_err("send_to: resolve", rc);
        return -1;
    }

    int last = 0;
    for (struct addrinfo* ai = res; ai; ai = ai->ai_next)
    {
        if (ai->ai_family != s->family) continue;

        int n = os_sendto(s->fd, p, (int)len, ai->ai_addr,
                          (fab_socklen_t)ai->ai_addrlen);
        if (n >= 0)
        {
            format_addr(ai->ai_addr, (fab_socklen_t)ai->ai_addrlen,
                        s->peer, sizeof s->peer);
            os_freeaddrinfo(res);
            clear_err();
            return n;
        }
        last = os_last_error();
    }

    os_freeaddrinfo(res);
    if (!g_err[0]) set_err("send_to", last);
    return -1;
}

extern "C" const char* fab_net_socket_recv_from(void* h, int max_bytes)
{
    clear_err();
    FabSocket* s = need(h);
    if (!s) return "";

    if (max_bytes <= 0)
    {
        set_err_msg("recv_from: max_bytes must be positive");
        return "";
    }
    if (max_bytes > (INT_MAX - 1)) max_bytes = INT_MAX - 1;

    char* buf = (char*)bump_alloc((size_t)max_bytes + 1);
    if (!buf) fab_oom();

    struct sockaddr_storage ss;
    fab_socklen_t slen = (fab_socklen_t)sizeof ss;

    int n;
    for (;;)
    {
        n = os_recvfrom(s->fd, buf, max_bytes, (struct sockaddr*)&ss, &slen);
        if (n >= 0) break;

        int e = os_last_error();
        if (is_intr(e)) continue;
        if (is_timeout(e)) set_err_msg("recv_from: timed out");
        else set_err("recv_from", e);
        n = -1;
        break;
    }

    if (n < 0)
    {
        buf[0] = '\0';
        return buf;
    }
    if (n == 0)
    {
        buf[0] = '\0';
        return buf;
    }

    format_addr((struct sockaddr*)&ss, slen, s->peer, sizeof s->peer);
    buf[n] = '\0';
    clear_err();
    return buf;
}
