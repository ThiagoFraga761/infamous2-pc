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
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

extern uint8_t* vm_base;

static int ok(uint32_t ea, uint32_t n) { return vm_base && ea >= 0x10000u && ea + n > ea && ea + n <= 0xC0000000u; }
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
static volatile uint32_t g_hero_ms;   /* when the hero was built */
static volatile int g_game_tid;      /* the thread that built the hero: the game loop */
#define NPC_MAX 512
static volatile uint32_t g_npc[NPC_MAX];
static volatile int g_nnpc;

#include <sys/syscall.h>
static uint32_t ms_now_c(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }
static int on_hero_ctor(ppu_context* c) { g_game_tid = (int)syscall(SYS_gettid); g_hero = (uint32_t)c->gpr[3]; g_hero_ms = ms_now_c(); fprintf(stderr, "[coop] CHero ctor this=0x%08X\n", g_hero); return 0; }
static int on_npc_ctor(ppu_context* c)
{
    uint32_t t = (uint32_t)c->gpr[3];
    int k = g_nnpc;
    g_npc[k % NPC_MAX] = t; g_nnpc = k + 1;
    return 0;
}


/* ---- puppet test: the game's own CXo::set_pos moves an NPC next to the hero.
 * set_pos(obj r3, world position v2) is the script teleport (0x46C884); it
 * works from the get_pos(0x46B568) the hero is read through, once per ~16 ms,
 * guarded against its own nested get_pos. PS3RECOMP_COOP_PUPPET=1. */
extern void coop_call_set_pos(ppu_context*); /* main.cpp: the lifted function has C++ linkage */
static int g_puppet_on;
static volatile uint32_t g_puppet;
static __thread int t_in_puppet;
static uint64_t g_last_ns;
static uint64_t g_puppet_gap_ns = 100000000ull;   /* PS3RECOMP_COOP_GAP_MS */

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static float rdpos(uint32_t o, int i) { return rdf(o + 0x90 + 4 * i); }


/* ---- network: PS3RECOMP_COOP_SEND=<ip>:<port> sends the hero's position 60
 * times a second; PS3RECOMP_COOP_RECV=<port> listens, and the puppet then
 * follows what arrives instead of standing 4 m from the local hero. One UDP
 * datagram: magic, sequence, x, y, z (big-endian floats are not needed: both
 * ends are this build on little-endian hosts). */
typedef struct { uint32_t magic, seq; float x, y, z; } coop_pkt;
#define COOP_MAGIC 0x434F4F50u
static volatile int g_recv_on;
static volatile float g_rx[3];
static volatile uint32_t g_rx_seq, g_rx_ms;

static uint32_t ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }

static void* net_send(void* arg)
{
    char buf[128]; snprintf(buf, sizeof buf, "%s", (const char*)arg);
    char* colon = strrchr(buf, ':');
    if (!colon) { fprintf(stderr, "[coop] COOP_SEND needs ip:port\n"); return NULL; }
    *colon = 0;
    struct sockaddr_in to = {0}; to.sin_family = AF_INET; to.sin_port = htons((uint16_t)atoi(colon + 1));
    if (inet_pton(AF_INET, buf, &to.sin_addr) != 1) { fprintf(stderr, "[coop] bad ip %s\n", buf); return NULL; }
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    uint32_t seq = 0;
    fprintf(stderr, "[coop] sending hero position to %s:%d\n", buf, atoi(colon + 1));
    for (;;) {
        usleep(16000);
        uint32_t h = g_hero;
        if (!h || !ok(h, 0x2BC0)) continue;
        coop_pkt p = { COOP_MAGIC, seq++, rdpos(h, 0), rdpos(h, 1), rdpos(h, 2) };
        sendto(fd, &p, sizeof p, 0, (struct sockaddr*)&to, sizeof to);
    }
    return NULL;
}

static void* net_recv(void* arg)
{
    int port = atoi((const char*)arg);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr*)&a, sizeof a) != 0) { fprintf(stderr, "[coop] cannot bind udp %d\n", port); return NULL; }
    fprintf(stderr, "[coop] listening on udp %d\n", port);
    for (;;) {
        coop_pkt p;
        ssize_t n = recv(fd, &p, sizeof p, 0);
        if (n != (ssize_t)sizeof p || p.magic != COOP_MAGIC) continue;
        if (p.seq < g_rx_seq && g_rx_seq - p.seq < 1000) continue;   /* old, out of order */
        g_rx[0] = p.x; g_rx[1] = p.y; g_rx[2] = p.z; g_rx_seq = p.seq; g_rx_ms = ms_now();
        g_recv_on = 1;
    }
    return NULL;
}

static uint32_t pick_puppet(uint32_t hero)
{
    uint32_t best = 0; float bd = 1e30f;
    int n = g_nnpc < NPC_MAX ? g_nnpc : NPC_MAX;
    for (int k = 0; k < n; k++) {
        uint32_t o = g_npc[k];
        if (!o || o == hero || !ok(o, 0x2070) || rd32(o) < 0x800000 || rd32(o) > 0x940000) continue;
        if (rdpos(o, 3) != 1.0f) continue;
        float dx = rdpos(o, 0) - rdpos(hero, 0), dy = rdpos(o, 1) - rdpos(hero, 1);
        float d = dx * dx + dy * dy;
        if (d > 1.0f && d < bd && d < 8000.0f * 8000.0f) { bd = d; best = o; }
    }
    return best;
}

static int puppet_tick(ppu_context* c)
{
    if (!g_puppet_on || t_in_puppet) return 0;
    uint32_t hero = g_hero;
    if (!hero || (int)syscall(SYS_gettid) != g_game_tid) return 0;   /* one thread only: set_pos races the world update otherwise */
    /* the hero is built while the save still loads; set_pos on an NPC the world has not
     * taken yet hangs the game. Wait until the world has been running a while. */
    if (ms_now_c() - g_hero_ms < 30000u) return 0;
    static int first = 1;
    if (first) { first = 0; fprintf(stderr, "[coop] get_pos(hero) hook live\n"); }
    uint64_t t = now_ns();
    if (t - g_last_ns < g_puppet_gap_ns) return 0;
    g_last_ns = t;
    if (!g_puppet) {
        g_puppet = pick_puppet(hero);
        if (g_puppet) fprintf(stderr, "[coop] puppet = NPC 0x%08X vt=0x%08X\n", g_puppet, rd32(g_puppet));
        return 0;
    }
    if (rd32(g_puppet) < 0x800000 || rd32(g_puppet) > 0x940000) { g_puppet = 0; return 0; }
    /* The thread's own context, saved and put back: a copy is a second "thread" to the
     * atomics layer (reservations, SPU coherence marks) and left the main loop spinning. */
    ppu_context saved = *c;
    ppu_context* tp = c;
    tp->gpr[3] = g_puppet;
    float p[4];
    if (g_recv_on) {
        if (ms_now() - g_rx_ms > 2000) return 0;      /* the other side went quiet */
        p[0] = g_rx[0]; p[1] = g_rx[1]; p[2] = g_rx[2]; p[3] = 1.0f;
        /* Two characters in the same spot are two colliders inside each other: the
         * solver hung the game. Keep the puppet at least 2 m from the local hero. */
        float dx = p[0] - rdpos(hero, 0), dy = p[1] - rdpos(hero, 1);
        if (dx * dx + dy * dy < 200.0f * 200.0f) { p[0] = rdpos(hero, 0) + 200.0f; p[1] = rdpos(hero, 1); }
    } else {
        p[0] = rdpos(hero, 0) + 400.0f; p[1] = rdpos(hero, 1); p[2] = rdpos(hero, 2); p[3] = 1.0f;
    }
    uint8_t* v = (uint8_t*)&tp->vr[2];
    for (int i = 0; i < 4; i++) { uint32_t u; memcpy(&u, &p[i], 4); v[4*i] = u >> 24; v[4*i+1] = u >> 16; v[4*i+2] = u >> 8; v[4*i+3] = u; }
    t_in_puppet = 1;
    coop_call_set_pos(tp);
    t_in_puppet = 0;
    *c = saved;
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
    { const char* p = getenv("PS3RECOMP_COOP_PUPPET"); if (p && p[0] == '1') { g_puppet_on = 1; { const char* g = getenv("PS3RECOMP_COOP_GAP_MS"); if (g && atoi(g) > 0) g_puppet_gap_ns = (uint64_t)atoi(g) * 1000000ull; } ppu_native_register(0x000DF64Cu, puppet_tick); } }
}

void coop_start(void)
{
    const char* e = getenv("PS3RECOMP_COOP_PROBE");
    if (!e || e[0] != '1') return;
    pthread_t nt;
    { const char* a = getenv("PS3RECOMP_COOP_SEND"); if (a && *a && pthread_create(&nt, NULL, net_send, (void*)a) == 0) pthread_detach(nt); }
    { const char* a = getenv("PS3RECOMP_COOP_RECV"); if (a && *a && pthread_create(&nt, NULL, net_recv, (void*)a) == 0) pthread_detach(nt); }
    pthread_t t;
    if (pthread_create(&t, NULL, probe, NULL) == 0) pthread_detach(t);
}
