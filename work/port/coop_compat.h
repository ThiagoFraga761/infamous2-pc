/* coop_compat.h - what the co-op mod (coop.c, coop_netplay.c) needs from the
 * host that is not the same on Linux, Windows (MinGW-w64) and macOS (clang).
 * C (gnu11/gnu17), header only. docs/coop/MOD_BUILD.md says which lines of
 * coop.c use what.
 *
 *   coop_tid()                      the calling thread's id, an int (syscall(SYS_gettid) on Linux)
 *   coop_mono_ns() / coop_mono_ms() CLOCK_MONOTONIC
 *   coop_sleep_us(us)               usleep
 *   coop_setenv(name, value)        setenv(name, value, 1)
 *   coop_backtrace(buf, n)          execinfo's backtrace; 0 frames where there is none
 *   coop_sock_t, COOP_BAD_SOCK      a UDP socket and its failure value
 *   coop_sock_init()                WSAStartup once on Windows; 1 = ready
 *   coop_udp_open() / coop_sock_close()
 *   coop_sendto(), coop_recv()      the BSD calls, with the casts Winsock wants
 *
 * Include it before any other system header in the .c: on Windows winsock2.h
 * must come before windows.h. */
#ifndef COOP_COMPAT_H
#define COOP_COMPAT_H

#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#  define _GNU_SOURCE   /* syscall(), usleep() and setenv() under -std=c17 */
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <pthread.h>
#  include <sys/socket.h>
#  include <unistd.h>
#  if defined(__linux__)
#    include <sys/syscall.h>
#  endif
#  if defined(__linux__) || defined(__APPLE__)
#    include <execinfo.h>
#    define COOP_HAVE_BACKTRACE 1
#  endif
#endif

/* ---- threads ------------------------------------------------------------ */
static inline int coop_tid(void)
{
#if defined(_WIN32)
    return (int)GetCurrentThreadId();
#elif defined(__linux__)
    return (int)syscall(SYS_gettid);
#elif defined(__APPLE__)
    uint64_t t = 0;
    pthread_threadid_np(NULL, &t);
    return (int)t;
#else
    return (int)(intptr_t)pthread_self();
#endif
}

/* ---- clock -------------------------------------------------------------- */
static inline uint64_t coop_mono_ns(void)
{
#ifdef _WIN32
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart / f.QuadPart) * 1000000000ull +
           (uint64_t)(c.QuadPart % f.QuadPart) * 1000000000ull / (uint64_t)f.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
#endif
}
static inline uint32_t coop_mono_ms(void) { return (uint32_t)(coop_mono_ns() / 1000000ull); }

static inline void coop_sleep_us(unsigned us)
{
#ifdef _WIN32
    Sleep(us < 1000u ? 1u : us / 1000u);
#else
    usleep(us);
#endif
}

/* ---- environment -------------------------------------------------------- */
static inline int coop_setenv(const char* name, const char* value)
{
#ifdef _WIN32
    return _putenv_s(name, value) == 0 ? 0 : -1;
#else
    return setenv(name, value, 1);
#endif
}

/* ---- backtrace (diagnostics only) --------------------------------------- */
static inline int coop_backtrace(void** buf, int n)
{
#ifdef COOP_HAVE_BACKTRACE
    return backtrace(buf, n);
#else
    (void)buf; (void)n;
    return 0;
#endif
}

/* ---- UDP ---------------------------------------------------------------- */
#ifdef _WIN32
typedef SOCKET coop_sock_t;
#  define COOP_BAD_SOCK INVALID_SOCKET
static inline int coop_sock_init(void)
{
    static volatile LONG s_state;   /* 0 not tried, 1 ready, 2 failed */
    if (s_state == 0) {
        WSADATA w;
        InterlockedCompareExchange(&s_state, WSAStartup(MAKEWORD(2, 2), &w) == 0 ? 1 : 2, 0);
    }
    return s_state == 1;
}
static inline void coop_sock_close(coop_sock_t s) { closesocket(s); }
#else
typedef int coop_sock_t;
#  define COOP_BAD_SOCK (-1)
static inline int coop_sock_init(void) { return 1; }
static inline void coop_sock_close(coop_sock_t s) { close(s); }
#endif

static inline coop_sock_t coop_udp_open(void)
{
    if (!coop_sock_init()) return COOP_BAD_SOCK;
    return socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
}
static inline long coop_sendto(coop_sock_t s, const void* p, size_t n, const struct sockaddr_in* to)
{
    return (long)sendto(s, (const char*)p, (int)n, 0, (const struct sockaddr*)to, (int)sizeof *to);
}
static inline long coop_recv(coop_sock_t s, void* p, size_t n)
{
    return (long)recv(s, (char*)p, (int)n, 0);
}

#endif /* COOP_COMPAT_H */
