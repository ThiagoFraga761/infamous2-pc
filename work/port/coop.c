/* Co-op groundwork: a read-only probe of the hero object in guest memory.
 * PS3RECOMP_COOP_PROBE=1 prints, twice a second, the hero pointer candidates
 * and the float vectors around the transform, so a move in the game shows
 * which offsets are the position. Nothing is written to the guest. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

extern uint8_t* vm_base;

static int ok(uint32_t ea, uint32_t n) { return vm_base && ea >= 0x10000u && ea + n > ea && ea + n <= 0x40000000u; }
static uint32_t rd32(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }
static float rdf(uint32_t ea) { uint32_t u = rd32(ea); float f; memcpy(&f, &u, 4); return f; }

static void dump_vecs(const char* tag, uint32_t base, uint32_t from, uint32_t to)
{
    if (!ok(base + from, to - from + 16)) return;
    for (uint32_t o = from; o < to; o += 16)
        fprintf(stderr, "[coop] %s+0x%03X: % .3f % .3f % .3f % .3f\n", tag, o,
                rdf(base + o), rdf(base + o + 4), rdf(base + o + 8), rdf(base + o + 12));
}

/* Observers on the constructors: they log `this` and let the lifted code run
 * (a hook that returns 0 has not handled the call). CHero::CHero is 0x14E914,
 * CNpc::CNpc 0x1E0900. */
#include "ppu_context.h"
extern int ppu_native_register(uint32_t addr, int (*fn)(ppu_context*));

static volatile uint32_t g_hero;
static volatile uint32_t g_npc[16];
static volatile int g_nnpc;

static int on_hero_ctor(ppu_context* c) { g_hero = (uint32_t)c->gpr[3]; fprintf(stderr, "[coop] CHero ctor this=0x%08X\n", g_hero); return 0; }
static int on_npc_ctor(ppu_context* c)
{
    uint32_t t = (uint32_t)c->gpr[3];
    int k = g_nnpc;
    if (k < 16) { g_npc[k] = t; g_nnpc = k + 1; }
    fprintf(stderr, "[coop] CNpc ctor this=0x%08X (#%d)\n", t, k);
    return 0;
}

static void* probe(void* arg)
{
    (void)arg;
    for (;;) {
        usleep(500000);
        if (!vm_base) continue;
        uint32_t h = g_hero;
        if (h && ok(h, 0x2BC0)) { fprintf(stderr, "[coop] hero 0x%08X\n", h); dump_vecs("hero", h, 0x80, 0xD0); }
        for (int k = 0; k < g_nnpc && k < 3; k++)
            if (ok(g_npc[k], 0x2070)) { fprintf(stderr, "[coop] npc#%d 0x%08X\n", k, g_npc[k]); dump_vecs("npc", g_npc[k], 0x90, 0xB0); }
    }
    return NULL;
}

/* Registered before main, like the other native entries: the table is read
 * when the first guest function runs. */
__attribute__((constructor)) static void coop_register(void)
{
    const char* e = getenv("PS3RECOMP_COOP_PROBE");
    if (!e || e[0] != '1') return;
    fprintf(stderr, "[coop] observers registered\n");
    ppu_native_register(0x0014E914u, on_hero_ctor);
    ppu_native_register(0x001E0900u, on_npc_ctor);
}

void coop_start(void)
{
    const char* e = getenv("PS3RECOMP_COOP_PROBE");
    if (!e || e[0] != '1') return;
    pthread_t t;
    if (pthread_create(&t, NULL, probe, NULL) == 0) pthread_detach(t);
}
