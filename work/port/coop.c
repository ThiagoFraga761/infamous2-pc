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
#include <math.h>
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
static int on_hero_ctor(ppu_context* c) { if (g_hero) { fprintf(stderr, "[coop] CHero ctor again: 0x%08X (hero 1 stays 0x%08X)\n", (uint32_t)c->gpr[3], g_hero); return 0; } g_game_tid = (int)syscall(SYS_gettid); g_hero = (uint32_t)c->gpr[3]; g_hero_ms = ms_now_c(); fprintf(stderr, "[coop] CHero ctor this=0x%08X\n", g_hero); return 0; }
#include <execinfo.h>
static volatile uint32_t g_hero_rec;
static __thread uint32_t t_last_rec;     /* the record the generic Create-by-id was last given */
static int on_create_by_id(ppu_context* x) { t_last_rec = (uint32_t)x->gpr[3]; return 0; }

static int on_hero_create(ppu_context* x)
{
    if (!g_hero_rec && t_last_rec && ok(t_last_rec, 0x44)) {
        g_hero_rec = t_last_rec;
        fprintf(stderr, "[coop] hero record = 0x%08X\n", g_hero_rec);
        for (int i = 0; i < 17; i += 4) fprintf(stderr, "[coop]   rec+%02X: %08X %08X %08X %08X\n", i * 4, rd32(g_hero_rec + i * 4), rd32(g_hero_rec + i * 4 + 4), rd32(g_hero_rec + i * 4 + 8), rd32(g_hero_rec + i * 4 + 12));
    }
    void* bt[24]; int n = backtrace(bt, 24);
    fprintf(stderr, "[coop] CHero::Create heap(r3)=0x%08X r4=0x%08X r5=0x%08X r6=0x%08X\n", (uint32_t)x->gpr[3], (uint32_t)x->gpr[4], (uint32_t)x->gpr[5], (uint32_t)x->gpr[6]);
    for (int i = 0; i < n; i++) fprintf(stderr, "[coop]   bt %d %p\n", i, bt[i]);
    return 0;
}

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
extern void coop_call_set_heading(ppu_context*);
extern void coop_call_spawn(ppu_context*);
extern void coop_call_weak_remove(ppu_context*);
extern void coop_call_weak_add(ppu_context*);
static int g_clone_mode;
extern void coop_call_set_pos(ppu_context*); /* main.cpp: the lifted function has C++ linkage */
static int g_puppet_on;
static volatile uint32_t g_puppet;
static __thread int t_in_puppet;
static uint64_t g_last_ns;
static float g_yaw, g_yaw_x, g_yaw_y; static int g_yaw_have;
static float g_yaw_off;   /* PS3RECOMP_COOP_YAW_DEG: where the game's zero heading points */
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
#define RXH 32
static volatile float g_rh[RXH][2]; static volatile uint32_t g_rh_ms[RXH]; static volatile int g_rh_n;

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
        { int k = g_rh_n % RXH; g_rh[k][0] = p.x; g_rh[k][1] = p.y; g_rh_ms[k] = g_rx_ms; g_rh_n++; }
        g_recv_on = 1;
    }
    return NULL;
}


/* PS3RECOMP_COOP_CLONE=1: the puppet is a second CHero built from the first one's record
 * (docs/coop/HERO_LOADER.md, section 5). func_001B2494(data, group, parent) builds it and
 * puts it in the world; CHero::CHero then made it "the hero" through the weak slot at
 * 0xA011A4, which is handed back to the first hero. */
static uint32_t make_clone(ppu_context* c, uint32_t h1)
{
    uint32_t D = g_hero_rec, X = rd32(h1 + 0x18), Y = rd32(h1 + 0x1C);
    /* data[0] is the record's asset id (0x23B for Cole), not the class id: the class comes from the record */
    if (!D || !ok(D, 0x44) || D != rd32(h1 + 0x14)) { fprintf(stderr, "[coop] clone: record 0x%08X is not the hero's own (obj+0x14 = 0x%08X)\n", D, rd32(h1 + 0x14)); return 0; }
    if (rd32(0xA011A4u) != h1) { fprintf(stderr, "[coop] clone: global hero 0x%08X is not 0x%08X\n", rd32(0xA011A4u), h1); return 0; }
    ppu_context saved = *c;
    c->gpr[3] = D; c->gpr[4] = X; c->gpr[5] = Y;
    coop_call_spawn(c);
    uint32_t h2 = (uint32_t)c->gpr[3];
    *c = saved;
    if (!h2) { fprintf(stderr, "[coop] clone: spawn returned 0\n"); return 0; }
    /* give the global back to the first hero, as the constructor took it */
    saved = *c; c->gpr[3] = h2 + 8; c->gpr[4] = 0xA011A4u; coop_call_weak_remove(c); *c = saved;
    { uint32_t be = __builtin_bswap32(h1); memcpy(vm_base + 0xA011A4u, &be, 4); }
    saved = *c; c->gpr[3] = h1 + 8; c->gpr[4] = 0xA011A4u; coop_call_weak_add(c); *c = saved;
    fprintf(stderr, "[coop] clone: hero 2 = 0x%08X vt=0x%08X, global back to 0x%08X\n", h2, rd32(h2), rd32(0xA011A4u));
    return h2;
}


/* ---- clone motion: a shadow pad the clone reads, filled from the remote's velocity ----
 * docs/coop/CLONE_MOTION.md plan A2. The clone's pad pointer (+0x2B4) points at a
 * private copy of pad 1 in unused guest memory; each frame the stick floats are
 * written there, so the clone's own movement skills run and play the real animations.
 * The stick is relative to the local camera, whose yaw is calibrated from the local
 * hero: world heading of its velocity minus the angle of pad 0's stick. */
#define SHADOW_PAD 0x5A000000u
#define PAD0 0xA058D0u
#define PAD1 0xA05F60u
static int g_shadow_ok;
static float g_cam_off; static int g_cam_have;
static float g_stick_flip = 1.0f;       /* PS3RECOMP_COOP_STICK_FLIP=-1 mirrors the turn */
static void wrf(uint32_t ea, float f) { uint32_t u; memcpy(&u, &f, 4); u = __builtin_bswap32(u); memcpy(vm_base + ea, &u, 4); }
static void wr32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + ea, &v, 4); }

static void make_shadow_pad(uint32_t clone)
{
    memcpy(vm_base + SHADOW_PAD, vm_base + PAD1, 0x690);
    wr32(SHADOW_PAD + 0x600, 0); wr32(SHADOW_PAD + 0x20, 1); wr32(SHADOW_PAD + 0x24, 1);
    for (uint32_t o = 4; o <= 0x1C; o += 4) wr32(SHADOW_PAD + o, 0);
    wr32(clone + 0x2B4, SHADOW_PAD);
    g_shadow_ok = 1;
    fprintf(stderr, "[coop] clone reads a shadow pad at 0x%08X\n", SHADOW_PAD);
}

static float angdiff(float a, float b) { float d = a - b; while (d > 3.14159265f) d -= 6.2831853f; while (d < -3.14159265f) d += 6.2831853f; return d; }

/* once per frame, on the game thread */
static void clone_motion(uint32_t hero)
{
    static float hx[8], hy[8]; static uint32_t ht[8]; static int hn;
    uint32_t now = ms_now_c();
    /* local hero velocity from the last ~100 ms, and the camera calibration */
    hx[hn % 8] = rdpos(hero, 0); hy[hn % 8] = rdpos(hero, 1); ht[hn % 8] = now; hn++;
    if (hn >= 8) {
        int a = (hn - 1) % 8, b = hn % 8;                 /* newest, oldest */
        float dt = (float)(ht[a] - ht[b]) / 1000.0f;
        if (dt > 0.05f) {
            float vx = (hx[a] - hx[b]) / dt, vy = (hy[a] - hy[b]) / dt;
            float sx = rdf(PAD0 + 4), sy = rdf(PAD0 + 8);
            if (sx * sx + sy * sy > 0.36f && vx * vx + vy * vy > 200.0f * 200.0f) {
                float off = atan2f(vy, vx) - g_stick_flip * atan2f(sy, sx);
                if (!g_cam_have) { g_cam_off = off; g_cam_have = 1; }
                else g_cam_off += 0.2f * angdiff(off, g_cam_off);
            }
        }
    }
    /* remote velocity from the packets ~100 ms apart */
    float sx = 0, sy = 0, mag = 0;
    int n = g_rh_n;
    if (g_recv_on && n >= 8 && now - g_rx_ms < 500) {
        int a = (n - 1) % RXH; uint32_t ta = g_rh_ms[a]; int b = a;
        for (int k = 1; k < RXH - 1 && k < n; k++) { int j = ((n - 1 - k) % RXH + RXH) % RXH; if (ta - g_rh_ms[j] >= 100) { b = j; break; } }
        float dt = (float)(ta - g_rh_ms[b]) / 1000.0f;
        if (b != a && dt > 0.05f) {
            float vx = (g_rh[a][0] - g_rh[b][0]) / dt, vy = (g_rh[a][1] - g_rh[b][1]) / dt;
            float sp = sqrtf(vx * vx + vy * vy);
            if (sp > 60.0f && g_cam_have) {
                float ang = g_stick_flip * (atan2f(vy, vx) - g_cam_off);
                mag = sp / 700.0f; if (mag > 1.0f) mag = 1.0f; if (mag < 0.25f) mag = 0.25f;
                sx = mag * cosf(ang); sy = mag * sinf(ang);
            }
        }
    }
    wrf(SHADOW_PAD + 4, sx); wrf(SHADOW_PAD + 8, sy); wrf(SHADOW_PAD + 0xC, mag);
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
    if (g_shadow_ok && g_puppet) clone_motion(hero);      /* every frame: the stick the clone runs on */
    uint64_t t = now_ns();
    if (t - g_last_ns < g_puppet_gap_ns) return 0;
    g_last_ns = t;
    if (!g_puppet) {
        g_puppet = g_clone_mode ? make_clone(c, hero) : pick_puppet(hero);
        if (g_clone_mode && !g_puppet) g_puppet_on = 0;   /* one try */
        if (g_puppet && g_clone_mode) make_shadow_pad(g_puppet);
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
        if (!g_clone_mode && dx * dx + dy * dy < 200.0f * 200.0f) { p[0] = rdpos(hero, 0) + 200.0f; p[1] = rdpos(hero, 1); }
    } else {
        p[0] = rdpos(hero, 0) + 400.0f; p[1] = rdpos(hero, 1); p[2] = rdpos(hero, 2); p[3] = 1.0f;
    }
    if (g_clone_mode && g_shadow_ok && g_recv_on) {
        /* the clone runs on its own (shadow pad); only pull it back when it has drifted */
        float ex = p[0] - rdpos(g_puppet, 0), ey = p[1] - rdpos(g_puppet, 1);
        if (ex * ex + ey * ey < 150.0f * 150.0f) { *c = saved; return 0; }
    }
    uint8_t* v = (uint8_t*)&tp->vr[2];
    for (int i = 0; i < 4; i++) { uint32_t u; memcpy(&u, &p[i], 4); v[4*i] = u >> 24; v[4*i+1] = u >> 16; v[4*i+2] = u >> 8; v[4*i+3] = u; }
    /* Facing: the direction of travel, once it has moved a hand's width. */
    int do_yaw = 0;
    if (g_yaw_have) {
        float ddx = p[0] - g_yaw_x, ddy = p[1] - g_yaw_y;
        if (ddx * ddx + ddy * ddy > 30.0f * 30.0f) { g_yaw = atan2f(ddy, ddx) + g_yaw_off; g_yaw_x = p[0]; g_yaw_y = p[1]; do_yaw = 1; }
    } else { g_yaw_x = p[0]; g_yaw_y = p[1]; g_yaw_have = 1; }
    t_in_puppet = 1;
    coop_call_set_pos(tp);
    *c = saved;
    if (do_yaw) {
        saved = *c;
        tp->gpr[3] = g_puppet; tp->fpr[1] = (double)g_yaw;
        coop_call_set_heading(tp);
        *c = saved;
    }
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
    ppu_native_register(0x006BCEE4u, on_hero_create);
    ppu_native_register(0x000AA718u, on_create_by_id);
    { const char* p = getenv("PS3RECOMP_COOP_PUPPET"); if (p && p[0] == '1') { g_puppet_on = 1; { const char* cl = getenv("PS3RECOMP_COOP_CLONE"); g_clone_mode = cl && cl[0] == '1'; } { const char* fl = getenv("PS3RECOMP_COOP_STICK_FLIP"); if (fl && atoi(fl) < 0) g_stick_flip = -1.0f; } { const char* y = getenv("PS3RECOMP_COOP_YAW_DEG"); if (y) g_yaw_off = (float)atof(y) * 3.14159265f / 180.0f; } { const char* g = getenv("PS3RECOMP_COOP_GAP_MS"); if (g && atoi(g) > 0) g_puppet_gap_ns = (uint64_t)atoi(g) * 1000000ull; } ppu_native_register(0x000DF64Cu, puppet_tick); } }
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
