/*
 * Sampling profiler of the main PPU thread (diagnostic, Windows, default off).
 *
 *   PS3_PROF_MAIN=1            sample every 1 ms (=<us> for another period)
 *   PS3_PROF_MAIN_TOP=40       entries printed per report
 *
 * port_prof_main_start() is called on the thread that will run the guest's
 * main PPU thread. A sampler thread suspends it, reads RIP, resumes it, and
 * counts the RIP by 16-byte bucket. Every 10 s it prints the most frequent
 * buckets as exe link-time VAs ([prof-main] 0x14xxxxxxx n pct) for
 * symbolization with nm, plus the share of samples outside the exe (system
 * DLLs: waits, the CRT, the driver) and then starts a new window.
 */
#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define PM_SLOTS (1u << 16)   /* open-addressing table of RIP buckets */

static HANDLE    s_target;
static uintptr_t s_base, s_end;
static uint64_t  s_key[PM_SLOTS];
static uint32_t  s_cnt[PM_SLOTS];
static uint32_t  s_total, s_outside, s_failed;

/* Samples outside the exe: the leaf (system DLL) RIP and the first return
 * address back inside the exe, found by unwinding the suspended thread. */
#define PM_PAIRS (1u << 14)
static struct { uint64_t leaf, caller, caller2; uint32_t n; } s_pair[PM_PAIRS];
static uint32_t s_nocaller;
static uint64_t s_lib_lo, s_lib_hi;   /* PS3_PROF_MAIN_LIBS=lo-hi (exe VAs): in-exe samples here are attributed to their caller too */

static void pm_pair(uint64_t leaf, uint64_t caller, uint64_t caller2)
{
    const uint64_t k = (leaf >> 4) * 0x9E3779B97F4A7C15ull ^ (caller >> 2) * 0xC2B2AE3D27D4EB4Full ^ (caller2 >> 3) * 0x165667B19E3779F9ull;
    uint32_t i = (uint32_t)(k >> 50) & (PM_PAIRS - 1);
    for (uint32_t n = 0; n < PM_PAIRS; n++, i = (i + 1) & (PM_PAIRS - 1)) {
        if (s_pair[i].n && s_pair[i].leaf == (leaf >> 4) && s_pair[i].caller == caller && s_pair[i].caller2 == caller2) { s_pair[i].n++; return; }
        if (!s_pair[i].n) { s_pair[i].leaf = leaf >> 4; s_pair[i].caller = caller; s_pair[i].caller2 = caller2; s_pair[i].n = 1; return; }
    }
}

/* "module!nearest-export+off" of an address in a system DLL (the export
 * table is all there is without symbols; kernelbase/ntdll export enough). */
static void pm_name(uint64_t addr, char* out, size_t cap)
{
    HMODULE m = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)(uintptr_t)addr, &m) || !m) { snprintf(out, cap, "?0x%llx", (unsigned long long)addr); return; }
    char path[MAX_PATH]; GetModuleFileNameA(m, path, sizeof path);
    const char* base = strrchr(path, '\\'); base = base ? base + 1 : path;
    const uint8_t* b = (const uint8_t*)m;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
    const IMAGE_DATA_DIRECTORY* dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    const uint32_t rva = (uint32_t)(addr - (uintptr_t)m);
    const char* best = NULL; uint32_t bestrva = 0;
    if (dd->VirtualAddress) {
        const IMAGE_EXPORT_DIRECTORY* ex = (const IMAGE_EXPORT_DIRECTORY*)(b + dd->VirtualAddress);
        const uint32_t* fn = (const uint32_t*)(b + ex->AddressOfFunctions);
        const uint32_t* nm = (const uint32_t*)(b + ex->AddressOfNames);
        const uint16_t* ord = (const uint16_t*)(b + ex->AddressOfNameOrdinals);
        for (uint32_t i = 0; i < ex->NumberOfNames; i++) {
            const uint32_t r = fn[ord[i]];
            if (r <= rva && r >= bestrva && !(r >= dd->VirtualAddress && r < dd->VirtualAddress + dd->Size)) { best = (const char*)(b + nm[i]); bestrva = r; }
        }
    }
    if (best) snprintf(out, cap, "%s!%s+0x%x", base, best, rva - bestrva);
    else snprintf(out, cap, "%s+0x%x", base, rva);
}

static void pm_count(uint64_t rip)
{
    const uint64_t k = rip >> 4;
    uint32_t i = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 48) & (PM_SLOTS - 1);
    for (uint32_t n = 0; n < PM_SLOTS; n++, i = (i + 1) & (PM_SLOTS - 1)) {
        if (s_key[i] == k) { s_cnt[i]++; return; }
        if (!s_key[i]) { s_key[i] = k; s_cnt[i] = 1; return; }
    }
}

static uint64_t pm_cpu_100ns(void)
{
    FILETIME cr, ex, kr, us;
    if (!GetThreadTimes(s_target, &cr, &ex, &kr, &us)) return 0;
    return (((uint64_t)kr.dwHighDateTime << 32) | kr.dwLowDateTime) + (((uint64_t)us.dwHighDateTime << 32) | us.dwLowDateTime);
}

static void pm_report(void)
{
    static uint64_t cpu0; static LARGE_INTEGER t0;
    LARGE_INTEGER nw, fq; QueryPerformanceCounter(&nw); QueryPerformanceFrequency(&fq);
    const uint64_t cpu = pm_cpu_100ns();
    if (t0.QuadPart) fprintf(stderr, "[prof-main] thread %lu cpu %.1f%% of wall\n", GetThreadId(s_target),
        100.0 * (double)(cpu - cpu0) / 1e7 / ((double)(nw.QuadPart - t0.QuadPart) / (double)fq.QuadPart));
    cpu0 = cpu; t0 = nw;
    const char* e = getenv("PS3_PROF_MAIN_TOP");
    int top = e ? atoi(e) : 40;
    if (top < 1 || top > 60000) top = 40;
    fprintf(stderr, "[prof-main] %u samples, %.1f%% outside the exe, %u failed\n",
            s_total, s_total ? 100.0 * s_outside / s_total : 0.0, s_failed);
    for (int t = 0; t < top; t++) {
        uint32_t best = 0, bi = 0;
        for (uint32_t i = 0; i < PM_SLOTS; i++) if (s_cnt[i] > best) { best = s_cnt[i]; bi = i; }
        if (!best) break;
        const uint64_t va = (s_key[bi] << 4) - s_base + 0x140000000ull;
        fprintf(stderr, "[prof-main] 0x%llx %u %.2f%%\n", (unsigned long long)va, best,
                100.0 * best / (s_total ? s_total : 1));
        s_cnt[bi] = 0;
    }
    /* outside the exe: caller in the exe <- leaf, most frequent first */
    fprintf(stderr, "[prof-main] outside-exe samples with no exe caller found: %u\n", s_nocaller);
    for (int t = 0; t < top; t++) {
        uint32_t best = 0, bi = 0;
        for (uint32_t i = 0; i < PM_PAIRS; i++) if (s_pair[i].n > best) { best = s_pair[i].n; bi = i; }
        if (!best) break;
        char nm[200];
        pm_name(s_pair[bi].leaf << 4, nm, sizeof nm);
        fprintf(stderr, "[prof-caller] 0x%llx 0x%llx <- %s %u %.2f%%\n",
                (unsigned long long)(s_pair[bi].caller - s_base + 0x140000000ull),
                (unsigned long long)(s_pair[bi].caller2 ? s_pair[bi].caller2 - s_base + 0x140000000ull : 0), nm, best,
                100.0 * best / (s_total ? s_total : 1));
        s_pair[bi].n = 0;
    }
    memset(s_pair, 0, sizeof s_pair); s_nocaller = 0;
    memset(s_key, 0, sizeof s_key); memset(s_cnt, 0, sizeof s_cnt);
    s_total = s_outside = s_failed = 0;
}

static DWORD WINAPI pm_thread(LPVOID p)
{
    const DWORD us = (DWORD)(uintptr_t)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    LARGE_INTEGER f, t0, now;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (;;) {
        if (us >= 1000) Sleep(us / 1000); else SwitchToThread();
        if (SuspendThread(s_target) == (DWORD)-1) { s_failed++; continue; }
        CONTEXT c; memset(&c, 0, sizeof c); c.ContextFlags = CONTEXT_FULL;
        const BOOL ok = GetThreadContext(s_target, &c);
        uint64_t leaf = 0, caller = 0, caller2 = 0;
        if (ok && s_lib_hi && c.Rip >= s_base + (s_lib_lo - 0x140000000ull) && c.Rip < s_base + (s_lib_hi - 0x140000000ull)) {
            /* a sample in the runtime libraries (emutls, winpthreads): who called into them */
            leaf = c.Rip;
            for (int d = 0; d < 16; d++) {
                DWORD64 ib = 0;
                const RUNTIME_FUNCTION* fe = RtlLookupFunctionEntry(c.Rip, &ib, NULL);
                if (fe) { PVOID hd = NULL; DWORD64 ef = 0;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, ib, c.Rip, (PRUNTIME_FUNCTION)fe, &c, &hd, &ef, NULL);
                } else { c.Rip = *(const DWORD64*)c.Rsp; c.Rsp += 8; }
                if (!c.Rip) break;
                if (!(c.Rip >= s_base + (s_lib_lo - 0x140000000ull) && c.Rip < s_base + (s_lib_hi - 0x140000000ull))) { caller = c.Rip; break; }
            }
        } else if (ok && !(c.Rip >= s_base && c.Rip < s_end)) {
            /* Unwind while the thread is still stopped: the first RIP back inside the exe. */
            leaf = c.Rip;
            for (int d = 0; d < 32; d++) {
                if (c.Rip >= s_base && c.Rip < s_end) {
                    if (!caller) caller = c.Rip; else if (c.Rip != caller) { caller2 = c.Rip; break; }
                } else if (caller) break;   /* left the exe again: the chain above is not ours */
                DWORD64 ib = 0;
                const RUNTIME_FUNCTION* fe = RtlLookupFunctionEntry(c.Rip, &ib, NULL);
                if (fe) {
                    PVOID hd = NULL; DWORD64 ef = 0;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, ib, c.Rip, (PRUNTIME_FUNCTION)fe, &c, &hd, &ef, NULL);
                } else {
                    c.Rip = *(const DWORD64*)c.Rsp; c.Rsp += 8;
                }
                if (!c.Rip) break;
            }
        }
        ResumeThread(s_target);
        if (!ok) { s_failed++; continue; }
        s_total++;
        if (!leaf) pm_count(c.Rip); else { if (!(leaf >= s_base && leaf < s_end)) s_outside++; if (caller) pm_pair(leaf, caller, caller2); else s_nocaller++; }
        QueryPerformanceCounter(&now);
        if ((now.QuadPart - t0.QuadPart) >= 10 * f.QuadPart) { pm_report(); t0 = now; }
    }
    return 0;
}

void port_prof_main_start(void)
{
    const char* e = getenv("PS3_PROF_MAIN");
    if (!e || !*e || *e == '0') return;
    long us = atol(e);
    if (us <= 1) us = 1000;
    HMODULE m = GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((const char*)m + ((const IMAGE_DOS_HEADER*)m)->e_lfanew);
    s_base = (uintptr_t)m; s_end = s_base + nt->OptionalHeader.SizeOfImage;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_target,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) {
        fprintf(stderr, "[prof-main] cannot open the main thread (%lu)\n", GetLastError());
        return;
    }
    { const char* l = getenv("PS3_PROF_MAIN_LIBS");
      if (l) { s_lib_lo = strtoull(l, (char**)&l, 16); if (*l == '-') s_lib_hi = strtoull(l + 1, NULL, 16); } }
    CreateThread(NULL, 256 * 1024, pm_thread, (LPVOID)(uintptr_t)us, 0, NULL);
    fprintf(stderr, "[prof-main] sampling the main PPU thread every %ld us\n", us);
}
#else
void port_prof_main_start(void) {}
#endif
