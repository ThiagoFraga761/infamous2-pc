/*
 * Hardware write watchpoints on fixed exe addresses (diagnostic, default off).
 *
 *   PS3_WATCH_EMUTLS=0x14e2bcfd0,0x14e2bcfc0,...   (up to 4, link-time VAs)
 *
 * Addresses are link-time virtual addresses (ImageBase 0x140000000, as nm
 * prints them); they are rebased to where the exe actually loaded. Each is
 * watched for 8-byte writes with DR0..DR3 on every thread of the process: a
 * watcher thread arms new threads every 20 ms. A first-in-chain vectored
 * handler logs every hit (thread, RIP as exe+offset, old->new value, unwound
 * stack, raw stack scan) and continues. The watcher also polls the values and
 * reports a change no hit explained (a write the CPU did not make: kernel I/O
 * into a stale buffer, a DMA, another process).
 */
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>

#define WATCH_MAX 4
#define ARMED_MAX 4096

static uintptr_t   w_addr[WATCH_MAX];
static uint64_t    s_last[WATCH_MAX];      /* value as of the last hit/poll */
static int         s_n;
static uintptr_t   s_base, s_end;          /* exe image range */
static volatile LONG s_hits;
static DWORD       s_armed[ARMED_MAX];
static int         s_narmed;
static PVOID       s_veh;
static DWORD       s_watcher_tid;
static HANDLE      s_out;

static void wlog(const char* fmt, ...)
{
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof buf - 1) n = sizeof buf - 1;
    DWORD w; WriteFile(s_out, buf, (DWORD)n, &w, NULL);
}

static uintptr_t rel(uintptr_t a) { return (a >= s_base && a < s_end) ? a - s_base : 0; }

static void dump_stack(const CONTEXT* fault)
{
    CONTEXT c = *fault;
    wlog("[watch]   unwind:");
    for (int i = 0; i < 40; i++) {
        DWORD64 ib = 0;
        PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(c.Rip, &ib, NULL);
        uintptr_t r = rel((uintptr_t)c.Rip);
        if (r) wlog(" exe+0x%llx", (unsigned long long)r);
        else   wlog(" %p", (void*)c.Rip);
        if (!rf) {               /* leaf: return address at [rsp] */
            if (!c.Rsp) break;
            c.Rip = *(DWORD64*)c.Rsp; c.Rsp += 8;
        } else {
            PVOID hd; DWORD64 ef;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, ib, c.Rip, rf, &c, &hd, &ef, NULL);
        }
        if (!c.Rip) break;
    }
    wlog("\n[watch]   stack-scan:");
    const uint64_t* sp = (const uint64_t*)fault->Rsp;
    int shown = 0;
    for (int i = 0; i < 1024 && shown < 48; i++) {
        MEMORY_BASIC_INFORMATION mbi;
        if (((uintptr_t)(sp + i) & 0xFFF) == 0 &&
            (!VirtualQuery(sp + i, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT)) break;
        uintptr_t r = rel((uintptr_t)sp[i]);
        if (r && r < 0x10000000) { wlog(" [%d]+0x%llx", i, (unsigned long long)r); shown++; }
    }
    wlog("\n");
}

static LONG CALLBACK watch_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = ep->ContextRecord;
    DWORD64 dr6 = c->Dr6;
    if (!(dr6 & 0xF)) return EXCEPTION_CONTINUE_SEARCH;
    for (int i = 0; i < s_n; i++) {
        if (!(dr6 & (1u << i))) continue;
        uint64_t nv = *(volatile uint64_t*)w_addr[i];
        uint64_t ov = s_last[i];
        s_last[i] = nv;
        LONG h = InterlockedIncrement(&s_hits);
        if (h <= 400) {
            wlog("[watch] HIT #%ld DR%d addr=exe+0x%llx tid=%lu rip=exe+0x%llx (%p) old=0x%llx new=0x%llx"
                 " rax=0x%llx rcx=0x%llx rdx=0x%llx rdi=0x%llx rsi=0x%llx r8=0x%llx\n",
                 h, i, (unsigned long long)rel(w_addr[i]), GetCurrentThreadId(),
                 (unsigned long long)rel((uintptr_t)c->Rip), (void*)c->Rip,
                 (unsigned long long)ov, (unsigned long long)nv,
                 (unsigned long long)c->Rax, (unsigned long long)c->Rcx, (unsigned long long)c->Rdx,
                 (unsigned long long)c->Rdi, (unsigned long long)c->Rsi, (unsigned long long)c->R8);
            dump_stack(c);
        }
    }
    c->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

static DWORD64 dr7_value(void)
{
    DWORD64 v = 0;
    for (int i = 0; i < s_n; i++)
        v |= (1ull << (2 * i)) | (1ull << (16 + 4 * i)) /* RW=01 write */ | (2ull << (18 + 4 * i)) /* LEN=8 */;
    return v;
}

static int arm_thread(DWORD tid)
{
    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, tid);
    if (!h) return 0;
    int ok = 0;
    if (SuspendThread(h) != (DWORD)-1) {
        CONTEXT c; memset(&c, 0, sizeof c);
        c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (GetThreadContext(h, &c)) {
            DWORD64* dr[4] = { &c.Dr0, &c.Dr1, &c.Dr2, &c.Dr3 };
            for (int i = 0; i < s_n; i++) *dr[i] = w_addr[i];
            c.Dr7 = dr7_value();
            c.Dr6 = 0;
            ok = SetThreadContext(h, &c) ? 1 : 0;
        }
        ResumeThread(h);
    }
    CloseHandle(h);
    return ok;
}

static int is_armed(DWORD tid)
{
    for (int i = 0; i < s_narmed; i++) if (s_armed[i] == tid) return 1;
    return 0;
}

static DWORD WINAPI watcher(LPVOID p)
{
    (void)p;
    DWORD pid = GetCurrentProcessId();
    unsigned pass = 0;
    for (;;) {
        /* Stay first in the vectored chain whatever registered after us. */
        if ((pass % 50) == 0) {
            PVOID nv = AddVectoredExceptionHandler(1, watch_veh);
            if (nv) { if (s_veh) RemoveVectoredExceptionHandler(s_veh); s_veh = nv; }
        }
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            THREADENTRY32 te; te.dwSize = sizeof te;
            int newly = 0;
            for (BOOL m = Thread32First(snap, &te); m; m = Thread32Next(snap, &te)) {
                if (te.th32OwnerProcessID != pid || te.th32ThreadID == s_watcher_tid) continue;
                /* Every 2 s re-arm all (a thread id can be reused by a new thread). */
                if (!is_armed(te.th32ThreadID) || (pass % 100) == 0) {
                    if (arm_thread(te.th32ThreadID) && !is_armed(te.th32ThreadID) && s_narmed < ARMED_MAX) {
                        s_armed[s_narmed++] = te.th32ThreadID; newly++;
                    }
                }
            }
            CloseHandle(snap);
            if (newly && pass > 0) wlog("[watch] armed %d new thread(s), %d total\n", newly, s_narmed);
        }
        for (int i = 0; i < s_n; i++) {
            uint64_t v = *(volatile uint64_t*)w_addr[i];
            if (v != s_last[i]) {
                Sleep(1);   /* a hit being logged right now updates s_last */
                if (*(volatile uint64_t*)w_addr[i] != s_last[i]) {
                    wlog("[watch] UNEXPLAINED change addr=exe+0x%llx 0x%llx -> 0x%llx (no DR hit)\n",
                         (unsigned long long)rel(w_addr[i]), (unsigned long long)s_last[i],
                         (unsigned long long)*(volatile uint64_t*)w_addr[i]);
                    s_last[i] = *(volatile uint64_t*)w_addr[i];
                }
            }
        }
        pass++;
        Sleep(20);
    }
    return 0;
}

void port_watch_emutls_start(void)
{
    const char* e = getenv("PS3_WATCH_EMUTLS");
    if (!e || !*e) return;
    s_out = GetStdHandle(STD_ERROR_HANDLE);
    HMODULE m = GetModuleHandleA(NULL);
    s_base = (uintptr_t)m;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(s_base + ((IMAGE_DOS_HEADER*)m)->e_lfanew);
    s_end = s_base + nt->OptionalHeader.SizeOfImage;
    const char* p = e;
    while (*p && s_n < WATCH_MAX) {
        char* end;
        unsigned long long v = strtoull(p, &end, 16);
        if (end == p) break;
        uintptr_t a = s_base + (uintptr_t)(v - 0x140000000ull);
        if ((a & 7) || a < s_base || a + 8 > s_end) { wlog("[watch] bad address %llx\n", v); }
        else { w_addr[s_n] = a; s_last[s_n] = *(volatile uint64_t*)a; s_n++; }
        p = end; while (*p == ',' || *p == ' ') p++;
    }
    if (!s_n) return;
    for (int i = 0; i < s_n; i++)
        wlog("[watch] DR%d exe+0x%llx (%p) initial=0x%llx\n", i, (unsigned long long)rel(w_addr[i]),
             (void*)w_addr[i], (unsigned long long)s_last[i]);
    s_veh = AddVectoredExceptionHandler(1, watch_veh);
    HANDLE th = CreateThread(NULL, 64 * 1024, watcher, NULL, 0, &s_watcher_tid);
    if (th) CloseHandle(th);
    /* The main thread is armed by the watcher's first pass; wait for it. */
    for (int i = 0; i < 100 && !is_armed(GetCurrentThreadId()); i++) Sleep(5);
    wlog("[watch] armed, main thread %s\n", is_armed(GetCurrentThreadId()) ? "yes" : "NO");
}
#else
void port_watch_emutls_start(void) {}
#endif
