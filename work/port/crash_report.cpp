/*
 * A report for the fatal signal no other handler took.
 *
 * Until now a crash left a core (when systemd-coredump kept one) and a log cut
 * short: the log pump (main.cpp) holds what was logged last in memory and in a
 * pipe, and a dying process takes that with it -- the SIGABRT of 12/11 09:00
 * ends its log one line after the cause. The core names host functions of a
 * binary that is rebuilt several times a day, so its addresses are worth
 * little a day later.
 *
 * This handler is installed first, before the runtime's own SIGSEGV/SIGBUS
 * handlers (the guest-pointer trap, the guard page, the write tracker, the
 * Win32 exception shim), and each of those hands a fault it does not own to
 * the handler that was there before it. So this one only ever sees a signal
 * nobody recovered from, and runs once, just before the process dies.
 *
 * What it writes, in this order (each step can fail; the earlier ones are the
 * ones worth most and the most likely to work):
 *   1. signal, faulting address and its guest offset, thread, host pc and the
 *      guest function it is in, the guest registers of this thread, the host
 *      backtrace with a guest function for every frame -- to the report file
 *      and to the real stderr, with nothing but write();
 *   2. the log pump drained (bounded, lock-free), then the last 64 KB of the
 *      run's log copied into the report;
 *   3. the runtime state (ps3_freeze_dump_to), as a stall dump does -- not
 *      for SIGABRT, which glibc raises with a heap lock possibly held.
 * Then the default action: the core is still made, as before.
 *
 * A 4 s alarm backs the whole thing: a handler that deadlocks (a lock the dying
 * thread held) would turn a crash into a hang, so SIGALRM ends it with SIGABRT
 * and its core.
 *
 * PS3_CRASH_FILE=<path> names the report; otherwise it goes beside the run's
 * log (PS3_FREEZE_LOG, which play.sh sets) as <log>.crash.txt, or to
 * PS3_CRASH_DIR/crash-<pid>.txt. With none of the three, only stderr gets it.
 * PS3_CRASH_REPORT=0 leaves the signals alone.
 */
#include "ppu_recomp.h"

#ifndef _WIN32
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

/* vm_base: ppu_recomp.h. */
extern "C" uint32_t ppu_prof_resolve_host(void* ra);
extern "C" int ps3_freeze_dump_to(const char* path, const char* why);
extern "C" PPU_THREAD_LOCAL ppu_context* g_active_ctx;
/* main.cpp, beside the log pump. */
extern "C" void port_log_drain_for_crash(void);
extern "C" int port_log_raw_stderr(void);
/* win32_compat.c in the toolkit: this thread's alternate signal stack. */
extern "C" void ps3_signal_altstack_thread(void);

namespace {

const int k_sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
struct sigaction s_prev[NSIG];
char s_path[1024];            /* the report, or "" */
char s_log[1024];             /* the run's log, or "" */
char s_exe[512];
long long s_exe_mtime;
volatile int s_resolve_ok;    /* ppu_prof_resolve_host's table is built */
uintptr_t s_lift_lo, s_lift_hi;   /* the host span of the lifted functions */
volatile int s_in_crash;
volatile int s_sig;

/* ---- formatting with nothing but write() ---- */
struct out { int fd[2]; };
void put(const out& o, const char* s, size_t n)
{
    for (int i = 0; i < 2; i++) {
        if (o.fd[i] < 0) continue;
        size_t off = 0;
        while (off < n) {
            const ssize_t w = write(o.fd[i], s + off, n - off);
            if (w <= 0) break;
            off += (size_t)w;
        }
    }
}
void puts_(const out& o, const char* s) { put(o, s, strlen(s)); }
void hex(const out& o, unsigned long long v, int digits = 0)
{
    char b[20]; int n = 0;
    do { b[n++] = "0123456789ABCDEF"[v & 15]; v >>= 4; } while (v && n < 16);
    while (n < digits && n < 16) b[n++] = '0';
    char r[22]; int k = 0; r[k++] = '0'; r[k++] = 'x';
    while (n) r[k++] = b[--n];
    put(o, r, (size_t)k);
}
void dec(const out& o, long long v)
{
    char b[24]; int n = 0; const int neg = v < 0;
    unsigned long long u = neg ? 0ull - (unsigned long long)v : (unsigned long long)v;
    do { b[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (neg) b[n++] = '-';
    char r[24]; int k = 0;
    while (n) r[k++] = b[--n];
    put(o, r, (size_t)k);
}
const char* sig_name(int s)
{
    switch (s) {
    case SIGSEGV: return "SIGSEGV"; case SIGBUS: return "SIGBUS"; case SIGILL: return "SIGILL";
    case SIGFPE: return "SIGFPE"; case SIGABRT: return "SIGABRT"; default: return "signal";
    }
}
void guest_of(const out& o, uintptr_t host)
{
    /* The resolver takes the greatest lifted entry below the address with no
     * upper bound: a frame in the runtime or in libc would come out as the
     * last lifted function. Only addresses inside the lifted span. */
    if (!s_resolve_ok || host < s_lift_lo || host > s_lift_hi) return;
    const uint32_t g = ppu_prof_resolve_host((void*)host);
    if (g) { puts_(o, " [guest fn "); hex(o, g, 8); puts_(o, "]"); }
}

void copy_log_tail(int fd)
{
    if (fd < 0 || !s_log[0]) return;
    const int in = open(s_log, O_RDONLY | O_CLOEXEC);
    if (in < 0) return;
    const off_t end = lseek(in, 0, SEEK_END);
    lseek(in, end > (64 << 10) ? end - (64 << 10) : 0, SEEK_SET);
    const char hdr[] = "\n== the last 64 KB of the log\n";
    if (write(fd, hdr, sizeof hdr - 1) < 0) {}
    char b[16384];
    ssize_t n;
    while ((n = read(in, b, sizeof b)) > 0)
        if (write(fd, b, (size_t)n) != n) break;
    close(in);
}

void on_alarm(int)
{
    /* The handler below hung. SIGABRT at its default: a core, then the end. */
    signal(SIGABRT, SIG_DFL);
    /* This thread may be the one inside the handler for SIGABRT, which is
     * blocked there: unblocked, or the raise only stays pending. */
    sigset_t m;
    sigemptyset(&m);
    sigaddset(&m, SIGABRT);
    pthread_sigmask(SIG_UNBLOCK, &m, NULL);
    raise(SIGABRT);
    syscall(SYS_tgkill, getpid(), (pid_t)syscall(SYS_gettid), SIGKILL);
}

void default_and_return(int sig, const siginfo_t* si)
{
    struct sigaction dfl;
    memset(&dfl, 0, sizeof dfl);
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    sigaction(sig, &dfl, NULL);
    /* A fault re-runs its instruction and dies of the default action. A
     * signal that was sent (kill, tgkill, raise, abort: si_code <= 0) does
     * not come back by itself: raised again here, at the default, for the
     * same end and the same core. */
    if (si && si->si_code <= 0) raise(sig);
}

void crash_handler(int sig, siginfo_t* si, void* uctx)
{
    if (__atomic_exchange_n(&s_in_crash, 1, __ATOMIC_ACQ_REL)) {
        /* A second thread dying while the first reports: let the first finish
         * (the alarm bounds it), then go the default way. */
        struct timespec ts = { 5, 0 };
        nanosleep(&ts, NULL);
        default_and_return(sig, si);
        return;
    }
    s_sig = sig;
    signal(SIGALRM, on_alarm);
    alarm(4);

    out o = { { -1, port_log_raw_stderr() } };
    if (s_path[0]) o.fd[0] = open(s_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);

    puts_(o, "\n[crash] ");
    puts_(o, sig_name(sig)); puts_(o, " ("); dec(o, sig); puts_(o, ") code "); dec(o, si ? si->si_code : 0);
    if (si && si->si_code > 0 && (sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE)) {
        const uintptr_t a = (uintptr_t)si->si_addr;
        puts_(o, " at "); hex(o, a);
        if (vm_base && a >= (uintptr_t)vm_base && a - (uintptr_t)vm_base < 0x100000000ull) {
            puts_(o, " = guest "); hex(o, a - (uintptr_t)vm_base, 8);
        }
    }
    if (si && si->si_code <= 0) { puts_(o, " sent by pid "); dec(o, si->si_pid); }
    puts_(o, "\n[crash] thread '");
    char name[17] = { 0 };
    prctl(PR_GET_NAME, name, 0, 0, 0);
    puts_(o, name); puts_(o, "' tid "); dec(o, (long long)syscall(SYS_gettid));
    puts_(o, " of pid "); dec(o, getpid());
#if defined(__linux__) && defined(__x86_64__)
    uintptr_t pc = 0;
    if (uctx) {
        const ucontext_t* uc = (const ucontext_t*)uctx;
        pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
        puts_(o, "\n[crash] host pc "); hex(o, pc); guest_of(o, pc);
        puts_(o, " sp "); hex(o, (uintptr_t)uc->uc_mcontext.gregs[REG_RSP]);
        /* A fault just below the stack pointer: the stack ran out (deep or
         * runaway recursion); the backtrace shows its innermost frames. */
        if (si && si->si_code > 0 && sig == SIGSEGV) {
            const uintptr_t fa = (uintptr_t)si->si_addr, sp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
            if (fa < sp + 4096 && sp - fa < (1u << 20)) puts_(o, "\n[crash] STACK OVERFLOW: the fault is at the stack pointer");
        }
    }
#endif
    puts_(o, "\n[crash] binary "); puts_(o, s_exe); puts_(o, " mtime "); dec(o, s_exe_mtime);
    puts_(o, " (host addresses hold for that build only; the guest names hold for any)\n");

    ppu_context* c = g_active_ctx;
    if (c) {
        puts_(o, "[crash] guest registers of this thread: lr "); hex(o, (uint32_t)c->lr, 8);
        puts_(o, " ctr "); hex(o, (uint32_t)c->ctr, 8);
        for (int i = 0; i < 32; i++) {
            if (i % 8 == 0) { puts_(o, "\n  r"); dec(o, i); puts_(o, i < 10 ? " : " : ": "); }
            else puts_(o, " ");
            hex(o, (uint32_t)c->gpr[i], 8);
        }
        puts_(o, "\n");
    } else puts_(o, "[crash] not a guest thread (no PPU context)\n");

    void* bt[64];
    const int n = backtrace(bt, 64);
    puts_(o, "[crash] host backtrace (");
    dec(o, n); puts_(o, " frames; addr2line -fe <binary> <addr> on the same build):\n");
    for (int i = 0; i < n; i++) {
        puts_(o, "  #"); dec(o, i); puts_(o, " "); hex(o, (uintptr_t)bt[i]); guest_of(o, (uintptr_t)bt[i]);
        puts_(o, "\n");
    }
    if (o.fd[0] >= 0) backtrace_symbols_fd(bt, n, o.fd[0]);   /* the libraries' names */
    if (s_path[0]) { puts_(o, "[crash] report: "); puts_(o, s_path); puts_(o, "\n"); }

    /* 2. What the pump still held, then the log's end, into the report. */
    port_log_drain_for_crash();
    copy_log_tail(o.fd[0]);

    /* 3. The runtime's state. Racy reads by design (the stall dump makes the
     * same ones); skipped after an abort, which comes from inside malloc with
     * its lock possibly held, and fopen allocates. */
    if (sig != SIGABRT && s_path[0]) {
        char sp[1100];
        const size_t L = strlen(s_path);
        if (L + 7 < sizeof sp) {
            memcpy(sp, s_path, L); memcpy(sp + L, ".state", 7);
            ps3_freeze_dump_to(sp, "fatal signal");
        }
    }
    if (o.fd[0] >= 0) close(o.fd[0]);
    alarm(0);
    default_and_return(sig, si);
}

}  // namespace

/* Before every other handler (main.cpp calls it right after the log pump
 * starts), so it ends up last in their chains. */
extern "C" void port_crash_report_install(void)
{
    const char* off = getenv("PS3_CRASH_REPORT");
    if (off && off[0] == '0') return;
    const char* f = getenv("PS3_CRASH_FILE");
    const char* log = getenv("PS3_FREEZE_LOG");
    const char* dir = getenv("PS3_CRASH_DIR");
    if (log && *log) snprintf(s_log, sizeof s_log, "%s", log);
    if (f && *f) snprintf(s_path, sizeof s_path, "%s", f);
    else if (s_log[0]) {
        size_t L = strlen(s_log);
        if (L > 4 && !strcmp(s_log + L - 4, ".log")) L -= 4;
        snprintf(s_path, sizeof s_path, "%.*s.crash.txt", (int)L, s_log);
    } else if (dir && *dir) snprintf(s_path, sizeof s_path, "%s/crash-%d.txt", dir, (int)getpid());
    const ssize_t n = readlink("/proc/self/exe", s_exe, sizeof s_exe - 1);
    s_exe[n > 0 ? n : 0] = 0;
    struct stat st;
    if (s_exe[0] && stat(s_exe, &st) == 0) s_exe_mtime = (long long)st.st_mtime;
    /* backtrace() loads libgcc's unwinder on its first call, which allocates:
     * once here, not first in a handler. */
    { void* b[4]; backtrace(b, 4); }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    /* SA_ONSTACK needs a stack to go to: without one a stack overflow kills
     * the process with no report (docs/AUTOPLAY_FINDINGS.md 2). This thread
     * here; every thread the runtime makes gets its own at its start
     * (CreateThread's trampoline, ppu_host_thread_proc). */
    ps3_signal_altstack_thread();
    for (int s : k_sigs) sigaction(s, &sa, &s_prev[s]);
}

/* After the lifted table is registered: ppu_prof_resolve_host sorts it on its
 * first call (qsort, which may allocate), so that call is made here. */
extern "C" void port_crash_report_ready(void)
{
    ppu_prof_resolve_host(NULL);
    uintptr_t lo = UINTPTR_MAX, hi = 0;
    for (uint64_t i = 0; i < function_table_count; i++) {
        const uintptr_t h = (uintptr_t)function_table[i].func;
        if (!h) continue;
        if (h < lo) lo = h;
        if (h > hi) hi = h;
    }
    if (!hi) return;
    s_lift_lo = lo;
    s_lift_hi = hi + (256u << 10);   /* the last function's body */
    s_resolve_ok = 1;
}

#else
/* Windows: no signals. A top-level filter prints what the process knows about its own death -- the exception, the
 * registers, and every word of the stack that points into the exe as an offset from its base, which `nm -n` turns
 * into the call path (the build has no PDB). Then the system handles it as before. */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
static LONG WINAPI win_crash_filter(EXCEPTION_POINTERS* ep)
{
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    const EXCEPTION_RECORD* er = ep->ExceptionRecord;
    const CONTEXT* c = ep->ContextRecord;
    const uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const uintptr_t size = nt->OptionalHeader.SizeOfImage;
    fprintf(stderr, "\n[crash] exception 0x%08lX at rip=0x%llX (exe+0x%llX) in thread %lu\n", (unsigned long)er->ExceptionCode,
            (unsigned long long)c->Rip, (unsigned long long)(c->Rip - base), (unsigned long)GetCurrentThreadId());
    {
        HMODULE hm = NULL;
        char mn[260] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)c->Rip, &hm) && hm)
            GetModuleFileNameA(hm, mn, sizeof mn);
        fprintf(stderr, "[crash] rip module %s +0x%llX\n", mn, (unsigned long long)(c->Rip - (uintptr_t)hm));
    }
    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
        fprintf(stderr, "[crash] %s of 0x%llX\n", er->ExceptionInformation[0] == 0 ? "read" : er->ExceptionInformation[0] == 1 ? "write" : "execute",
                (unsigned long long)er->ExceptionInformation[1]);
    fprintf(stderr, "[crash] rsp=0x%llX (rsp & 15 = %llu) rbp=0x%llX rax=0x%llX rcx=0x%llX rdx=0x%llX rbx=0x%llX rsi=0x%llX rdi=0x%llX\n",
            (unsigned long long)c->Rsp, (unsigned long long)(c->Rsp & 15), (unsigned long long)c->Rbp, (unsigned long long)c->Rax,
            (unsigned long long)c->Rcx, (unsigned long long)c->Rdx, (unsigned long long)c->Rbx, (unsigned long long)c->Rsi, (unsigned long long)c->Rdi);
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)c->Rsp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT) {
        const uintptr_t end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        uintptr_t n = 0;
        for (uintptr_t a = c->Rsp & ~(uintptr_t)7; a + 8 <= end && n < 4096; a += 8, n++) {
            const uintptr_t v = *(const uintptr_t*)a;
            if (v >= base && v < base + size) fprintf(stderr, "[crash]   rsp+0x%llX: exe+0x%llX\n", (unsigned long long)(a - c->Rsp), (unsigned long long)(v - base));
        }
    }
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}
extern "C" void port_crash_report_install(void) { SetUnhandledExceptionFilter(win_crash_filter); }
extern "C" void port_crash_report_ready(void) {}
#endif
