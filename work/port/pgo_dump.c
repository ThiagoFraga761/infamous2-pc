/* Only in a PORT_PPU_PGO=gen build (CMakeLists.txt): the game is stopped with a
 * signal as often as it exits, and clang's profile runtime writes only from
 * atexit. This thread rewrites the whole counter set every
 * PS3RECOMP_PGO_DUMP_SECS (default 20) seconds to $PS3RECOMP_PGO_FILE.{0,1}.profraw,
 * without the %m merge mode: each write replaces the file with the cumulative
 * counts. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

extern int __llvm_profile_write_file(void);
extern void __llvm_profile_set_filename(const char*);

static void* pgo_dump_thread(void* arg)
{
    (void)arg;
    const char* e = getenv("PS3RECOMP_PGO_DUMP_SECS");
    unsigned secs = e && atoi(e) > 0 ? (unsigned)atoi(e) : 20u;
    /* Alternate between two files: a kill in the middle of a write leaves the
     * other one whole. Merge them with llvm-profdata afterwards (scripts/pgo-collect.sh
     * takes the newer of the two). */
    const char* base = getenv("PS3RECOMP_PGO_FILE");
    if (!base) base = "ppu";
    char name[512];
    for (unsigned n = 0;; n++) {
        sleep(secs);
        snprintf(name, sizeof name, "%s.%u.profraw", base, n & 1u);
        __llvm_profile_set_filename(name);
        __llvm_profile_write_file();
    }
    return NULL;
}

__attribute__((constructor)) static void pgo_dump_start(void)
{
    pthread_t t;
    if (pthread_create(&t, NULL, pgo_dump_thread, NULL) == 0)
        pthread_detach(t);
}
