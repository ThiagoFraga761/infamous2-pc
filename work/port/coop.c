/* Co-op groundwork: a read-only probe of the hero object in guest memory.
 * PS3RECOMP_COOP_PROBE=1 prints, twice a second, the hero pointer candidates
 * and the float vectors around the transform, so a move in the game shows
 * which offsets are the position. Nothing is written to the guest. */
#include "coop_compat.h"   /* first: winsock2.h before anything pulls in windows.h */
#include "coop_remote.h"   /* cv_host_alternate: online co-op streams P2's view (docs/coop/REMOTE_VIDEO.md) */
#include "coop_ally.h"     /* P2 as Zeke/Kuo/Nix: PS3RECOMP_COOP_P2_CHAR (docs/coop/ALLIES.md) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>
#include <time.h>
#include <math.h>

extern uint8_t* vm_base;

static int ok(uint32_t ea, uint32_t n) { return vm_base && ea >= 0x10000u && ea + n > ea && ea + n <= 0xC0000000u; }
static uint32_t rd32(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }
static float rdf(uint32_t ea) { uint32_t u = rd32(ea); float f; memcpy(&f, &u, 4); return f; }
static void wrf(uint32_t ea, float f) { uint32_t u; memcpy(&u, &f, 4); u = __builtin_bswap32(u); memcpy(vm_base + ea, &u, 4); }
static void wr32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + ea, &v, 4); }
#define GLOBAL_HERO 0xA011A4u     /* the game's "the hero" weak slot */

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
extern const struct ppu_native_desc* ppu_native_table(int* n);   /* ppu_native.cpp: the hooks registered so far */

static volatile uint32_t g_hero;
static volatile uint32_t g_hero_ms;   /* when the hero was built */
static volatile int g_game_tid;      /* the thread that built the hero: the game loop */
#define NPC_MAX 512
static volatile uint32_t g_npc[NPC_MAX];
static volatile int g_nnpc;

static uint32_t ms_now_c(void) { return coop_mono_ms(); }
static __thread int t_in_spawn;          /* make_clone is building the clone: its CHero is not a new world */
static void coop_world_reset(void);
static uint32_t g_pairs_dropped;
static int g_script_init = 1;   /* PS3RECOMP_COOP_INIT=0 skips the clone's init script */
static uint32_t g_vf79_blocked;
/* A second CHero outside make_clone is a new world (a load, a death, a fast travel): the old
 * hero and clone are gone, so every pointer kept on them is dropped and the clone is made
 * again once the new world has run 30 s. */
static int on_hero_ctor(ppu_context* c)
{
    uint32_t h = (uint32_t)c->gpr[3];
    if (g_hero && t_in_spawn) { fprintf(stderr, "[coop] CHero ctor (clone): 0x%08X\n", h); return 0; }
    if (g_hero) { fprintf(stderr, "[coop] CHero ctor again: 0x%08X, new world (hero 1 was 0x%08X)\n", h, g_hero); coop_world_reset(); }
    g_game_tid = coop_tid(); g_hero = h; g_hero_ms = ms_now_c();
    fprintf(stderr, "[coop] CHero ctor this=0x%08X\n", g_hero);
    return 0;
}
#include "coop_net.h"
static volatile uint32_t g_hero_rec;
static __thread uint32_t t_last_rec;     /* the record the generic Create-by-id was last given */
static int on_create_by_id(ppu_context* x) { t_last_rec = (uint32_t)x->gpr[3]; return 0; }

static int on_hero_create(ppu_context* x)
{
    if (!t_in_spawn && t_last_rec && ok(t_last_rec, 0x44) && t_last_rec != g_hero_rec) {
        g_hero_rec = t_last_rec;
        fprintf(stderr, "[coop] hero record = 0x%08X\n", g_hero_rec);
        for (int i = 0; i < 17; i += 4) fprintf(stderr, "[coop]   rec+%02X: %08X %08X %08X %08X\n", i * 4, rd32(g_hero_rec + i * 4), rd32(g_hero_rec + i * 4 + 4), rd32(g_hero_rec + i * 4 + 8), rd32(g_hero_rec + i * 4 + 12));
    }
    void* bt[24]; int n = coop_backtrace(bt, 24);
    fprintf(stderr, "[coop] CHero::Create heap(r3)=0x%08X r4=0x%08X r5=0x%08X r6=0x%08X\n", (uint32_t)x->gpr[3], (uint32_t)x->gpr[4], (uint32_t)x->gpr[5], (uint32_t)x->gpr[6]);
    for (int i = 0; i < n; i++) fprintf(stderr, "[coop]   bt %d %p\n", i, bt[i]);
    return 0;
}

/* docs/coop/CLONE_AUTOSAVE.md (a1): the clone's CHeroGunSkill must not run the power sync (0x162D38):
 * it rewrites the shared power slots and asks for an autosave every frame. */
static volatile uint32_t g_puppet_ref;
static int on_power_sync(ppu_context* x)
{
    uint32_t cl = g_puppet_ref;
    if (!cl || !ok(cl, 0x380) || rd32(cl) != 0x8DD9F8u) return 0;   /* BUG_HUNT.md M4: a freed clone is not read through */
    uint32_t m = rd32(cl + 0x378);
    if (ok(m, 0x38) && (uint32_t)x->gpr[3] == rd32(m + 0x34)) return 1;     /* the clone's own skill: skip */
    return 0;
}


/* observers of the skill setup of the hero: who starts the hero's script, with what */
static volatile uint32_t g_tk[4];      /* hero1 vf83, clone vf83, hero1 mgr, clone mgr */
static int g_m2_on;                    /* PS3RECOMP_COOP_MENU2 (the per-player menus, further down) */
/* CHero::vf83 (0x14D968) opens the pause menu (record 688) when IS_PAUSE_ENABLED (+0x1F06) is on and
 * START is down on the hero's own pad [code, 0x14D9A0..0x14DA38]. The clone's copy of the flag is
 * the one its spawn left (scripts drive hero 1's): P2 may pause when P1 may. */
static int on_tick_hero(ppu_context* x)
{
    uint32_t o = (uint32_t)x->gpr[3];
    if (o == g_hero) g_tk[0]++;
    else if (o && o == g_puppet_ref) {
        g_tk[1]++;
        if (g_m2_on && g_hero && ok(o, 0x1F08) && ok(g_hero, 0x1F08)) vm_base[o + 0x1F06] = vm_base[g_hero + 0x1F06];
    }
    return 0;
}
static int on_tick_mgr(ppu_context* x)
{
    uint32_t o = (uint32_t)x->gpr[3];
    if (g_hero && ok(g_hero, 0x380) && o == rd32(g_hero + 0x378)) g_tk[2]++;
    else if (g_puppet_ref && ok(g_puppet_ref, 0x380) && o == rd32(g_puppet_ref + 0x378)) g_tk[3]++;
    return 0;
}
static int skill_obs(ppu_context* x, const char* tag)
{
    uint32_t obj = (uint32_t)x->gpr[3];
    if (!obj || obj < 0x10000u || obj > 0xBF000000u) return 0;
    uint32_t owner = ok(obj, 0x34) ? rd32(obj + 0x30) : 0;
    int is_hero = ok(obj, 4) && rd32(obj) == 0x8DD9F8u;
    int owner_hero = owner > 0x10000u && owner < 0xBF000000u && ok(owner, 4) && rd32(owner) == 0x8DD9F8u;
    if (!is_hero && !owner_hero) return 0;
    uint32_t h = is_hero ? obj : owner;
    fprintf(stderr, "[coop skill] %s lr=0x%08X obj=0x%08X(%s) r4=0x%08X r5=0x%08X r6=0x%08X r7=0x%08X\n", tag, (uint32_t)x->lr, obj, h == g_puppet_ref ? "clone" : "hero1", (uint32_t)x->gpr[4], (uint32_t)x->gpr[5], (uint32_t)x->gpr[6], (uint32_t)x->gpr[7]);
    return 0;
}
static int on_so1(ppu_context* x) { return skill_obs(x, "SCRIPT_4DB65C"); }
static int on_so2(ppu_context* x) { return skill_obs(x, "SET_ROOT_4DB6A4"); }
static int on_so3(ppu_context* x) { return skill_obs(x, "SCHED_3421F8"); }
static int on_so4(ppu_context* x) { return skill_obs(x, "SETUP_34200C"); }
static int on_so5(ppu_context* x) { return skill_obs(x, "MGR_2F4B5C"); }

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
extern void coop_call_set_root_skill(ppu_context*);
extern void coop_call_claim_pad(ppu_context*);
extern void coop_call_wake(ppu_context*);
extern void coop_call_zone_update(ppu_context*);   /* func_00140C28, r3 = obj+0x380 */
extern void coop_call_unfreeze(ppu_context*);      /* func_00342A78, r3 = obj */
extern void coop_call_step_reset(ppu_context*);   /* CStep::vf24 0x34B918, r3 = obj (CLONE_TELEPORT.md 6) */
extern void coop_call_snap_ground(ppu_context*);  /* CSo::SNAP_TO_GROUND 0x4DC1C4, r3 = obj */
extern int coop_call_addr(ppu_context*, uint32_t addr);
extern void coop_call_script_init(ppu_context*);  /* func_001B0BCC, r3 = obj: the record's init script (CLONE_SPAWN_INIT.md step 6) */
/* coop_netplay.c (NET_V2 M1): in net mode the clone runs on pad 1, fed from the network */
extern int  coop_netplay_on(void);
extern void coop_netplay_publish(uint32_t hero);
extern void coop_netplay_tick(ppu_context* c, uint32_t hero, uint32_t clone);
/* PS3RECOMP_COOP_MODE: "stream" = one world, the second player is a real second controller on port 1
 * (Sunshine/Moonlight, or any pad); "net" = two worlds, positions over UDP (coop_net). */
static int g_mode;   /* 0 off, 1 stream, 2 net */
static float g_leash = 1500.0f;   /* stream: the clone is pulled back beside the hero beyond this (cm) */
static int g_skills_mode;
static int g_clone_mode;
extern void coop_call_set_pos(ppu_context*); /* main.cpp: the lifted function has C++ linkage */
static int g_puppet_on;
static volatile uint32_t g_puppet;
static __thread int t_in_puppet;
static uint64_t g_last_ns;
static float g_yaw, g_yaw_x, g_yaw_y; static int g_yaw_have;
static float g_yaw_off;   /* PS3RECOMP_COOP_YAW_DEG: where the game's zero heading points */
static uint64_t g_puppet_gap_ns = 100000000ull;   /* PS3RECOMP_COOP_GAP_MS */

static uint64_t now_ns(void) { return coop_mono_ns(); }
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

static uint32_t ms_now(void) { return coop_mono_ms(); }

static void* net_send(void* arg)
{
    char buf[128]; snprintf(buf, sizeof buf, "%s", (const char*)arg);
    char* colon = strrchr(buf, ':');
    if (!colon) { fprintf(stderr, "[coop] COOP_SEND needs ip:port\n"); return NULL; }
    *colon = 0;
    struct sockaddr_in to = {0}; to.sin_family = AF_INET; to.sin_port = htons((uint16_t)atoi(colon + 1));
    if (inet_pton(AF_INET, buf, &to.sin_addr) != 1) { fprintf(stderr, "[coop] bad ip %s\n", buf); return NULL; }
    coop_sock_t fd = coop_udp_open();
    if (fd == COOP_BAD_SOCK) { fprintf(stderr, "[coop] no udp socket\n"); return NULL; }
    uint32_t seq = 0;
    fprintf(stderr, "[coop] sending hero position to %s:%d\n", buf, atoi(colon + 1));
    for (;;) {
        coop_sleep_us(16000);
        uint32_t h = g_hero;
        if (!h || !ok(h, 0x2BC0)) continue;
        coop_pkt p = { COOP_MAGIC, seq++, rdpos(h, 0), rdpos(h, 1), rdpos(h, 2) };
        coop_sendto(fd, &p, sizeof p, &to);
    }
    return NULL;
}

static void* net_recv(void* arg)
{
    int port = atoi((const char*)arg);
    coop_sock_t fd = coop_udp_open();
    if (fd == COOP_BAD_SOCK) { fprintf(stderr, "[coop] no udp socket\n"); return NULL; }
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr*)&a, sizeof a) != 0) { fprintf(stderr, "[coop] cannot bind udp %d\n", port); return NULL; }
    fprintf(stderr, "[coop] listening on udp %d\n", port);
    for (;;) {
        coop_pkt p;
        long n = coop_recv(fd, &p, sizeof p);
        if (n != (long)sizeof p || p.magic != COOP_MAGIC) continue;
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
    t_in_spawn = 1; coop_call_spawn(c); t_in_spawn = 0;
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


/* docs/coop/CLONE_ANIMATION.md R2: the second hero through the hero's own site spawn
 * (func_00158998), as the level builds hero 1. It comes with its own container: the power
 * objects (CLo), the particle systems and lightning the handlers fire at, the init script and
 * the root skill, none of which func_001B2494 gives. PS3RECOMP_COOP_SITE=0 keeps make_clone. */
#define SITE_OUT 0x5A001000u
static int g_site_mode = 1;
static uint32_t g_site_c2;      /* the clone's container: our ref (SITE_OUT) is released by coop_teardown */
static uint32_t g_site_c2_vt;   /* its vtable at spawn: the teardown checks it is still the same object */
#define VT_CRADIO 0x8E0290u     /* CRadio (TV_AUDIO): positional radio/TV audio, VOLUME +0xB0 */
static uint32_t make_site_clone(ppu_context* c, uint32_t h1)
{
    uint32_t C1 = rd32(rd32(h1 + 0x18) + 0x1C);
    if (!ok(C1, 0x40)) { fprintf(stderr, "[coop] site: hero container 0x%08X unreadable\n", C1); return 0; }
    uint32_t site = rd32(C1 + 0x34);
    if (!ok(site, 8) || rd32(site) != 0x8DE0F8u) { fprintf(stderr, "[coop] site: 0x%08X vt 0x%08X is not a CHeroSite\n", site, ok(site, 8) ? rd32(site) : 0); return 0; }
    if (rd32(0xA011A4u) != h1) { fprintf(stderr, "[coop] site: global hero 0x%08X is not 0x%08X\n", rd32(0xA011A4u), h1); return 0; }
    { uint32_t z = 0; memcpy(vm_base + SITE_OUT, &z, 4); }
    ppu_context saved = *c;
    c->gpr[3] = SITE_OUT; c->gpr[4] = site;
    coop_ally_swap_in(c, site, h1);   /* ALLIES.md: entry 0 -> the ally copy of the hero record, if P2_CHAR asks */
    t_in_spawn = 1; coop_call_addr(c, 0x00158998u); t_in_spawn = 0;
    coop_ally_swap_out();
    *c = saved;
    uint32_t C2 = rd32(SITE_OUT);
    if (!ok(C2, 0x30)) { fprintf(stderr, "[coop] site: spawn gave no container (0x%08X)\n", C2); return 0; }
    uint32_t list = rd32(C2 + 0x24), n = rd32(C2 + 0x28);
    uint32_t h2 = ok(list, 4) ? rd32(list) : 0;
    if (!h2 || h2 == h1 || rd32(h2) != 0x8DD9F8u) { fprintf(stderr, "[coop] site: container 0x%08X entry 0 = 0x%08X is not a new CHero\n", C2, h2); return 0; }
    /* the constructor made it the hero: hand the global back to hero 1 */
    saved = *c; c->gpr[3] = h2 + 8; c->gpr[4] = 0xA011A4u; coop_call_weak_remove(c); *c = saved;
    { uint32_t be = __builtin_bswap32(h1); memcpy(vm_base + 0xA011A4u, &be, 4); }
    saved = *c; c->gpr[3] = h1 + 8; c->gpr[4] = 0xA011A4u; coop_call_weak_add(c); *c = saved;
    g_site_c2 = C2; g_site_c2_vt = rd32(C2);
    /* which classes came along: the camera driver and HUD ones are candidates to unspawn */
    uint32_t vts[24] = {0}, cnt[24] = {0}; int nv = 0, radios = 0;
    for (uint32_t i = 0; i < n && i < 4096 && ok(list + 4 * i, 4); i++) {
        uint32_t o = rd32(list + 4 * i); if (!ok(o, 4)) continue;
        uint32_t vt = rd32(o); int k = 0;
        /* SPLIT_UI.md: the container's own copy of the hero's radio played every line a second time */
        if (vt == VT_CRADIO && ok(o, 0xE0)) { wrf(o + 0xB0, 0.0f); radios++; }
        for (; k < nv; k++) if (vts[k] == vt) break;
        if (k == nv && nv < 24) { vts[nv] = vt; nv++; }
        if (k < 24) cnt[k]++;
    }
    fprintf(stderr, "[coop] site: hero 2 = 0x%08X, container 0x%08X with %u objects (hero 1's: %u), global back to 0x%08X, pair list count %u (must stay 4), dropped %u\n", h2, C2, n, rd32(C1 + 0x28), rd32(0xA011A4u), rd32(0x9D66B4u), g_pairs_dropped);
    for (int k = 0; k < nv; k++) fprintf(stderr, "[coop] site:   vt 0x%08X x%u\n", vts[k], cnt[k]);
    if (radios) fprintf(stderr, "[coop] site: %d CRadio of the clone's container muted (VOLUME 0): the radio is heard once, from hero 1's\n", radios);
    return h2;
}

/* SITE_SPAWN_CRASH.md: 0x9D66A0's pair list is inline with 4 slots and its push_back
 * (0x101A88) has no bound; the clone's 4 pairs overwrote the +0x40 array header, the per-frame
 * update then walked a billion records and the game froze and crashed. Drop pushes into a full
 * inline list (any instance): the clone's pairs only miss that manager's tint. */
static int on_pair_push(ppu_context* x)
{
    uint32_t t = (uint32_t)x->gpr[3];
    if (!ok(t, 0x60) || rd32(t + 0x10) != t + 0x20 || rd32(t + 0x14) < 4) return 0;
    g_pairs_dropped++;
    fprintf(stderr, "[coop] pair list 0x%08X full: dropped a=0x%08X b=0x%08X lr=0x%08X\n",
            t, (uint32_t)x->gpr[4], (uint32_t)x->gpr[5], (uint32_t)x->lr);
    return 1;
}

/* ---- CLONE_INPUT_BLEED.md O0 observers (PS3RECOMP_COOP_BLEED=1, read-only) ---- */
#define VMSTK_DATA 0x9BF770u   /* func_00076AE0/76B08 on 0x9BF760: running script VMs {data, count} */
#define VMSTK_N    0x9BF774u
static uint32_t script_self(void)
{
    uint32_t n = rd32(VMSTK_N), data = rd32(VMSTK_DATA);
    if (!n || n > 64 || !ok(data + 4 * (n - 1), 4)) return 0;
    uint32_t vm = rd32(data + 4 * (n - 1));
    return ok(vm, 8) ? rd32(vm + 4) : 0;
}
/* 2 = the clone's world (H2, an object of its container, or parented under one), 1 = hero 1's, 0 = other */
static int world_of(uint32_t o)
{
    for (int i = 0; i < 8 && ok(o, 0x60); i++) {
        if (g_puppet_ref && o == g_puppet_ref) return 2;
        if (o == g_hero) return 1;
        uint32_t x = rd32(o + 0x18);
        if (ok(x, 0x20)) {
            uint32_t c = rd32(x + 0x1C);
            if (g_site_c2 && c == g_site_c2) return 2;
            if (g_hero && c == rd32(rd32(g_hero + 0x18) + 0x1C)) return 1;
        }
        o = rd32(o + 0x1C);                       /* parent */
    }
    return 0;
}
static const char* W[3] = { "lvl", "P1", "P2" };
static int obs_event(ppu_context* x)
{
    uint32_t id = (uint32_t)x->gpr[4];
    if (id < 2083 || id > 2085 || !g_puppet_ref) return 0;
    uint32_t o = (uint32_t)x->gpr[3], a = (uint32_t)x->gpr[7];
    uint32_t own = ok(a, 8) && ok(rd32(a), 4) ? rd32(rd32(a)) : 0, pk = ok(a, 8) && ok(rd32(a + 4), 4) ? rd32(rd32(a + 4)) : 0;
    fprintf(stderr, "[bleed] ev %u to 0x%08X(%s) owner 0x%08X(%s) powerk %d lr=0x%08X\n",
            id, o, W[world_of(o)], own, W[world_of(own)], (int)pk, (uint32_t)x->lr);
    return 0;
}
static uint32_t g_hero_asks[3];
static int obs_hero_native(ppu_context* x)
{
    if (!g_hero) return 0;
    uint32_t s = script_self(); int w = world_of(s);
    if (g_hero_asks[w]++ < 40 || t_in_spawn)
        fprintf(stderr, "[bleed] script asks the hero: self 0x%08X vt 0x%08X (%s) spawn %d global 0x%08X\n",
                s, ok(s, 4) ? rd32(s) : 0, W[w], t_in_spawn, rd32(0xA011A4u));
    return 0;
}
static int obs_gun_call(ppu_context* x)
{
    uint32_t sk = (uint32_t)x->gpr[3], own = ok(sk, 0x20) ? rd32(sk + 0x1C) : 0, s = script_self();
    if (!g_puppet_ref) return 0;
    fprintf(stderr, "[bleed] gun call lr=0x%08X gun of 0x%08X(%s) by self 0x%08X(%s)\n",
            (uint32_t)x->lr, own, W[world_of(own)], s, W[world_of(s)]);
    return 0;
}
static int obs_fx(ppu_context* x)
{
    uint32_t o = (uint32_t)x->gpr[3]; int w = world_of(o);
    if (!g_puppet_ref || !w) return 0;
    uint32_t s = script_self();
    fprintf(stderr, "[bleed] fx 0x%08X vt 0x%08X (%s) by self 0x%08X(%s)\n", o, rd32(o), W[w], s, W[world_of(s)]);
    return 0;
}

/* docs/coop/SPLIT_MENU.md + SPLIT_UI.md: the menus one player opened (state shared with the menu2
 * block further down, next to the split screen). One entry per owned CMenu: the power menus 690/691,
 * the pause menu 688 and whatever those push or switch to. */
#define M2_MAX 8
typedef struct { volatile uint32_t menu; volatile int owner; int rec; int power; int pausey; int joined; int adopted;
                 uint8_t pause_saved; int pause_cleared;
                 uint32_t open_ms, clamped, refused, hidden[2], hero_asks, gate_said;
                 uint32_t joy_menu[6]; int32_t joy_was[6]; int njoy;
                 uint32_t kids[8]; int nkids; } m2_entry;   /* kids: CMenus activated under it (the visible pause page) */
static m2_entry g_m2[M2_MAX];
/* o is the menu, or a widget hanging under it (parent chain +0x1C) */
static int under_obj(uint32_t o, uint32_t top)
{
    for (int i = 0; i < 12 && o && ok(o, 0x20); i++) { if (o == top) return 1; o = rd32(o + 0x1C); }
    return 0;
}
/* the open owned menu entry that o hangs under, or -1 */
static int m2_entry_of(uint32_t o)
{
    for (int i = 0; i < M2_MAX; i++) if (g_m2[i].menu && g_m2[i].owner && under_obj(o, g_m2[i].menu)) return i;
    return -1;
}

/* BUG_HUNT.md H4: the global hero swapped for one call. Every PPU thread reads the global, so the swap
 * only happens on the game thread (-1 = not done, the caller declines), and it is put back only when
 * the call left what was written; a call that changed it keeps its change, unless that is the clone. */
static uint32_t g_swap_odd;
static int hero_swap_call(ppu_context* x, uint32_t addr, uint32_t as_hero)
{
    if (coop_tid() != g_game_tid || !as_hero) return -1;
    const uint32_t was = rd32(GLOBAL_HERO);
    wr32(GLOBAL_HERO, as_hero);
    const int ran = coop_call_addr(x, addr);
    const uint32_t now = rd32(GLOBAL_HERO);
    if (now == as_hero || (g_puppet_ref && now == g_puppet_ref)) wr32(GLOBAL_HERO, was);
    else if (g_swap_odd++ < 8)
        fprintf(stderr, "[coop] hero swap: 0x%08X set the global hero itself (0x%08X, swapped in 0x%08X, was 0x%08X): kept\n", addr, now, as_hero, was);
    return ran;
}

/* SPLIT_UI.md: the HUD of the clone's container (world 2) on P2's frames; set by the frame tracking
 * further down. 1 = the widgets hold P2's state for the coming frame. */
static volatile int g_hud_next;
static int g_hud2_on;

/* CLONE_INPUT_BLEED.md F1: script native 0x9AF (func_004C223C) returns "the hero". A script of
 * P2's container asking it got hero 1 and acted on him; give it the caller's own hero. */
static __thread int t_hero_native;
static uint32_t g_hero_redirects;
/* PS3RECOMP_COOP_PAUSE_HERO=p1: the scripts of P2's pause menu tree (not the power menus) get hero 1, as
 * in the game; the test that tells whether "the hero" = P2 is what closes P2's 688 at once */
static int g_pause_hero_p1;
static int on_get_hero(ppu_context* x)
{
    uint32_t cl = g_puppet_ref, h1 = rd32(GLOBAL_HERO);
    if (t_hero_native || !cl || h1 != g_hero) return 0;
    const uint32_t self = script_self();
    /* SPLIT_MENU.md M4: the power menu's script equips "the hero"; P2's menus get P2 */
    int menu_p2 = 0;
    const int me = g_m2_on ? m2_entry_of(self) : -1;
    if (me >= 0 && g_m2[me].owner == 2 && (g_m2[me].power || !g_pause_hero_p1)) {
        menu_p2 = 1;
        if (g_m2[me].hero_asks++ < 4) fprintf(stderr, "[coop] menu2: menu %d's script asked for the hero (self 0x%08X): gave P2\n", g_m2[me].rec, self);
    }
    if (!menu_p2 && world_of(self) != 2) return 0;
    uint64_t lr = x->lr;
    t_hero_native = 1; const int ran = hero_swap_call(x, 0x004C223Cu, cl); t_hero_native = 0;
    if (ran <= 0) return 0;                               /* not the game thread (or not callable): as the game does it */
    x->lr = lr;
    if (g_hero_redirects++ < 20) fprintf(stderr, "[coop] script of P2 asked for the hero: gave P2 (%u)\n", g_hero_redirects);
    return 1;
}

/* G1 (CLONE_POWERS.md P3): "x belongs to h" is asked with h = the global hero for bullets,
 * ammo and damage records. Ask again with the clone so P2's hits count as the hero's. */
static __thread int t_own;
static int on_owned_by(ppu_context* x)
{
    uint32_t cl = g_puppet_ref, h = (uint32_t)x->gpr[4];
    if (t_own || !cl || !x->gpr[3] || h != rd32(0xA011A4u)) return 0;
    ppu_context in = *x; uint64_t lr = x->lr;
    t_own = 1; coop_call_addr(x, 0x001B023Cu); t_own = 0;
    if ((uint32_t)x->gpr[3]) { x->lr = lr; return 1; }
    *x = in; x->gpr[4] = cl;
    t_own = 1; coop_call_addr(x, 0x001B023Cu); t_own = 0;
    x->lr = lr;
    return 1;
}

/* G6: bar and pole skills read the pad and the identity of the global hero. When the skill's
 * owner ([r3+0x1C]) is the clone, run it with the clone as the global for that one call. */
static __thread int t_swap;
static int swap_owner_call(ppu_context* x, uint32_t addr)
{
    uint32_t cl = g_puppet_ref, sk = (uint32_t)x->gpr[3];
    if (t_swap || !cl || !ok(sk, 0x20) || rd32(sk + 0x1C) != cl) return 0;
    uint64_t lr = x->lr;
    t_swap = 1; const int ran = hero_swap_call(x, addr, cl); t_swap = 0;
    if (ran <= 0) return 0;
    x->lr = lr;
    return 1;
}
static int on_bar5(ppu_context* x)  { return swap_owner_call(x, 0x0022A174u); }
static int on_bar8(ppu_context* x)  { return swap_owner_call(x, 0x00228A68u); }
static int on_pole5(ppu_context* x) { return swap_owner_call(x, 0x00221DC0u); }
static int on_pole6(ppu_context* x) { return swap_owner_call(x, 0x002218E0u); }
static int on_poleh(ppu_context* x) { return swap_owner_call(x, 0x002218D8u); }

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
static int g_mirror;   /* PS3RECOMP_COOP_MIRROR=1: the clone runs on a copy of the local pad (test of its skills) */
static uint32_t g_skills_log_ms;
static float g_cam_off; static int g_cam_have;
static float g_stick_flip = 1.0f;       /* PS3RECOMP_COOP_STICK_FLIP=-1 mirrors the turn */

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
static void clone_motion(uint32_t hero, const coop_state* rs, int have, uint32_t cl)
{
    if (g_mirror) { memcpy(vm_base + SHADOW_PAD + 4, vm_base + PAD0 + 4, 0x188 - 4); return; }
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
    /* the remote's interpolated velocity plus a pull toward its position (closed loop on the
     * stick: the clone's own locomotion does the moving, set_pos only snaps big errors) */
    float sx = 0, sy = 0, mag = 0;
    if (have && cl) {
        float ex = rs->x - rdpos(cl, 0), ey = rs->y - rdpos(cl, 1);
        float vx = rs->vx + 3.0f * ex, vy = rs->vy + 3.0f * ey;
        float sp = sqrtf(vx * vx + vy * vy);
        if (sp > 40.0f) {
            float ang = g_stick_flip * (atan2f(vy, vx) - (g_cam_have ? g_cam_off : 0.0f));
            mag = sp / 700.0f; if (mag > 1.0f) mag = 1.0f; if (mag < 0.2f) mag = 0.2f;
            sx = mag * cosf(ang); sy = mag * sinf(ang);
        }
    }
    wrf(SHADOW_PAD + 4, sx); wrf(SHADOW_PAD + 8, sy); wrf(SHADOW_PAD + 0xC, mag);
}


/* D1 of docs/coop/CLONE_SKILLS.md: the skill manager of both heroes, read-only */
static void log_skills(uint32_t h1, uint32_t cl)
{
    uint32_t hs[2] = { h1, cl };
    for (int i = 0; i < 2; i++) {
        uint32_t e = hs[i], m = rd32(e + 0x378);
        uint8_t frozen = vm_base[e + 0x375];
        fprintf(stderr, "[coop] skills %s 0x%08X mgr=0x%08X FROZEN=%u", i ? "clone" : "hero1", e, m, frozen);
        if (m && ok(m, 0x40)) {
            uint32_t r = rd32(m + 0x34);
            fprintf(stderr, " m28=%08X m2C=%08X m30=%08X root=0x%08X m38=%08X m3C=%08X", rd32(m + 0x28), rd32(m + 0x2C), rd32(m + 0x30), r, rd32(m + 0x38), rd32(m + 0x3C));
            if (r && ok(r, 0x60)) fprintf(stderr, " | root vt=%08X owner=%08X arg=%08X s2C=%08X s50=%08X s54=%08X", rd32(r), rd32(r + 0x1C), rd32(r + 0x20), rd32(r + 0x2C), rd32(r + 0x50), rd32(r + 0x54));
        }
        fprintf(stderr, "\n");
    }
}


/* docs/coop/CLONE_SKILLS.md 6.1/6.2: the clone is born FROZEN with an empty skill manager;
 * hero 1's root skill is a CHeroGunSkill (class id 383, arg 0xB4). Unfreeze, then build the
 * same root for the clone through func_002F6C38(manager, id, arg). */
/* Put the clone beside the hero and onto the ground: set_pos alone left it in the air with no
 * ground object (+0x390), and it fell through the map in CJumpSkill (docs/coop/CLONE_LIVE_DIFF.md). */
/* P1's last spot with ground under it (+0x390), kept by puppet_tick: a put-back while P1 is in the air
 * (falling off a roof) put P2 at P1's mid-air spot, once at z -10 inside the map with no ground, and the
 * body was thrown 400 m up and died [AUTOPLAY_FINDINGS.md 8, runs/autoplay_coop_20261113_074102] */
static float g_p1_ground_pos[3]; static int g_p1_ground_have;
static int g_pbt;                     /* the put-back test (stream_leash): 0 off, 1 the current rule, 2 the old rule */
static void place_clone(ppu_context* c, uint32_t hero, uint32_t cl, float side)
{
    ppu_context saved = *c;
    const int air = rd32(hero + 0x390) == 0 && g_p1_ground_have && g_pbt != 2;   /* 2: the test's old rule */
    float p[4] = { (air ? g_p1_ground_pos[0] : rdpos(hero, 0)) + side, air ? g_p1_ground_pos[1] : rdpos(hero, 1),
                   (air ? g_p1_ground_pos[2] : rdpos(hero, 2)) + 50.0f, 1.0f };
    c->gpr[3] = cl;
    uint8_t* v = (uint8_t*)&c->vr[2];
    for (int i = 0; i < 4; i++) { uint32_t u; memcpy(&u, &p[i], 4); v[4*i] = u >> 24; v[4*i+1] = u >> 16; v[4*i+2] = u >> 8; v[4*i+3] = u; }
    const int was_in = t_in_puppet;                   /* BUG_HUNT.md M3: callers inside puppet_tick stay guarded after this */
    t_in_puppet = 1;
    coop_call_set_pos(c); *c = saved;
    c->gpr[3] = cl; coop_call_step_reset(c); *c = saved;
    c->gpr[3] = cl; coop_call_snap_ground(c); *c = saved;
    t_in_puppet = was_in;
}

static void give_clone_skills(ppu_context* c, uint32_t h1, uint32_t cl)
{
    uint32_t m1 = rd32(h1 + 0x378), m2 = rd32(cl + 0x378);
    if (!m1 || !m2) return;
    uint32_t r1 = rd32(m1 + 0x34);
    if (!r1) return;
    uint32_t arg = rd32(r1 + 0x20);
    uint32_t id = 0;
    switch (rd32(r1)) { case 0x8DE430u: id = 383; break; case 0x8E4C00u: id = 351; break; default: break; }
    if (!id) { fprintf(stderr, "[coop] skills: hero 1 root vtable 0x%08X is not mapped\n", rd32(r1)); return; }
    /* docs/coop/CLONE_SPAWN_INIT.md steps 3-5. The clone entered the world near the origin, so
     * its zone activation (+0x380) holds the zone of that spot and keeps it frozen or out of the
     * solve list. Put it beside the hero, let the activation read the zone of the new spot, and
     * thaw it the game's way: func_00342A78 also turns the movement controller (+0xF4) back on
     * and registers the character, which writing the FROZEN byte (+0x375) by hand skipped. */
    {
        place_clone(c, h1, cl, 200.0f);
        ppu_context saved = *c;
        unsigned fz0 = vm_base[cl + 0x375];
        c->gpr[3] = cl + 0x380; coop_call_zone_update(c); *c = saved;
        unsigned fz1 = vm_base[cl + 0x375];
        if (fz1) { c->gpr[3] = cl; coop_call_unfreeze(c); *c = saved; }
        fprintf(stderr, "[coop] skills: clone thaw: FROZEN %u -> zone update %u -> unfreeze %u | zone +44C=0x%08X state +43C=0x%08X A8=%d\n",
                fz0, fz1, vm_base[cl + 0x375], rd32(cl + 0x44C), rd32(cl + 0x43C), (int)rd32(cl + 0xA8));
    }
    if (g_script_init && g_puppet_ref == cl && !g_site_c2) {   /* the site spawn ran it already */
        /* the record's init script: on hero 1 it sets the skill traits and clips (the run gets its
         * speed from the active clip), the power handlers and the effect children
         * (CLONE_LOCOMOTION.md F1, CLONE_ANIMATION.md R3). */
        ppu_context s0 = *c;
        c->gpr[3] = cl; coop_call_script_init(c); *c = s0;
        fprintf(stderr, "[coop] skills: clone init script ran: root 0x%08X pending %d/0x%X, power handlers +91C?, pad claims blocked %u\n",
                rd32(m2 + 0x34), (int)rd32(m2 + 0x28), rd32(m2 + 0x2C), g_vf79_blocked);
    }
    if (rd32(m2 + 0x34)) return;
    ppu_context saved = *c;
    /* func_002F6C38 applies the PENDING request in the manager (+0x28 id, +0x2C arg, -1 = none)
     * when the owner is set (+0x30) and there is no root yet (+0x34): file it, then run it. */
    wr32(m2 + 0x28, id); wr32(m2 + 0x2C, arg);
    c->gpr[3] = m2; c->gpr[4] = id; c->gpr[5] = arg;
    coop_call_set_root_skill(c);
    *c = saved;
    fprintf(stderr, "[coop] skills: clone root set (id %u arg 0x%X) -> mgr root 0x%08X, FROZEN %u\n", id, arg, rd32(m2 + 0x34), vm_base[cl + 0x375]);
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



/* stream mode: the clone claims pad port 1 (CPo::vf79) so the second controller drives it */
static void claim_pad1(ppu_context* c, uint32_t cl)
{
    ppu_context saved = *c;
    c->gpr[3] = cl; c->gpr[4] = 1;
    coop_call_claim_pad(c);
    *c = saved;
    fprintf(stderr, "[coop] stream: clone claimed pad 1 -> +2B4=0x%08X joyid=%d\n", rd32(cl + 0x2B4), (int)rd32(cl + 0x2BC));
}

/* ---- split screen E1 (docs/coop/SPLIT_SCREEN.md section 7, milestone M0), PS3RECOMP_COOP_VIEW2=1 ----
 * A second CView on pad 1 and a second camera following the clone, kept out of the render list:
 * nothing on screen changes, the clone's stick becomes relative to cam2. Every step checks what it
 * reads and stops with a log line instead of going on with unexpected state. */
#define RMGR        0xA26C80u     /* render manager */
#define DEF_VIEW    0xA32EB8u     /* [mgr+0xC238] default view */
#define RLIST       0xA32EC0u     /* [mgr+0xC240] render list head (link view+0x2F4) */
#define RARRAY      0xA3326Cu     /* array of view+0x60, count 0xA33270, capacity 0xA33278 */
#define VT_CVIEW    0x8F0FD0u
#define VT_CCMSTD   0x8D7F18u
#define VT_CHERO    0x8DD9F8u
#define GAME_TOC    0x973528u
static int g_view2_on;
static uint32_t g_v2, g_cam2, g_view2_ms;
static int g_view2_done;          /* one try per world */
static volatile int g_view2_ready; /* A1..A4 all went through: v2 is on pad 1 with cam2 bound */

/* a lifted function with r3..r5, the thread's context saved and put back; returns r3 */
static uint32_t v2_call(ppu_context* c, uint32_t addr, uint32_t a, uint32_t b, uint32_t d)
{
    ppu_context saved = *c;
    c->gpr[2] = GAME_TOC; c->gpr[3] = a; c->gpr[4] = b; c->gpr[5] = d;
    uint32_t r = 0;
    if (addr == 0x001B2494u) { coop_call_spawn(c); r = (uint32_t)c->gpr[3]; }
    else if (coop_call_addr(c, addr)) r = (uint32_t)c->gpr[3];
    else fprintf(stderr, "[coop] view2: 0x%08X is not in coop_call_addr\n", addr);
    *c = saved;
    return r;
}
static int in_render_list(uint32_t v, int* count)
{
    int n = 0, hit = 0;
    for (uint32_t x = rd32(RLIST); x && n < 16 && ok(x, 0x300); x = rd32(x + 0x2F4), n++) if (x == v) hit = 1;
    if (count) *count = n;
    return hit;
}
static void v2_hold(uint32_t o) { wr32(o + 4, rd32(o + 4) + 1); }   /* the +4 refcount, as func_002CFF24 holds the default view */

/* spawn one object the way func_002CFF24 / CPo::vf75 do: alloc block (descriptor), ref it, optional
 * +0x10 record id, func_001B2494(block, 0, 0), release the block */
static uint32_t v2_spawn(ppu_context* c, const char* tag, uint32_t desc, uint32_t alloc_fn, uint32_t rec_id)
{
    if (rd32(desc) != alloc_fn || rd32(desc + 4) != GAME_TOC) {
        fprintf(stderr, "[coop] view2: %s descriptor 0x%08X = 0x%08X/0x%08X, expected 0x%08X/0x%08X: skip\n", tag, desc, rd32(desc), rd32(desc + 4), alloc_fn, GAME_TOC);
        return 0;
    }
    uint32_t blk = v2_call(c, alloc_fn, 0, 0, 0);
    if (!ok(blk, 0x34)) { fprintf(stderr, "[coop] view2: %s block alloc gave 0x%08X: skip\n", tag, blk); return 0; }
    v2_call(c, 0x001B2614u, blk, 0, 0);
    if (rec_id) wr32(blk + 0x10, rec_id);
    uint32_t o = v2_call(c, 0x001B2494u, blk, 0, 0);
    v2_call(c, 0x001B2624u, blk, 0, 0);
    fprintf(stderr, "[coop] view2: %s block 0x%08X -> obj 0x%08X vt 0x%08X\n", tag, blk, o, ok(o, 4) ? rd32(o) : 0);
    return o;
}

static void view2_setup(ppu_context* c, uint32_t h1, uint32_t cl)
{
    g_view2_done = 1;
    uint32_t v1 = rd32(DEF_VIEW);
    int n0 = 0; in_render_list(0, &n0);
    fprintf(stderr, "[coop] view2: start | clone 0x%08X vt 0x%08X joyid %d +2B4 0x%08X | default view 0x%08X vt 0x%08X cam 0x%08X | mgr+A7EC %u | pad0 views 0x%08X pad1 views 0x%08X | render list 0x%08X n=%d array %d/%d\n",
            cl, rd32(cl), (int)rd32(cl + 0x2BC), rd32(cl + 0x2B4), v1, ok(v1, 4) ? rd32(v1) : 0, ok(v1, 0x320) ? rd32(v1 + 0x318) : 0,
            rd32(RMGR + 0xA7EC), rd32(PAD0 + 0x67C), rd32(PAD1 + 0x67C), rd32(RLIST), n0, (int)rd32(0xA33270u), (int)rd32(0xA33278u));
    if (!ok(cl, 0x400) || rd32(cl) != VT_CHERO || cl == h1) { fprintf(stderr, "[coop] view2: clone is not a second CHero: skip\n"); return; }
    if ((int)rd32(cl + 0x2BC) != 1) { fprintf(stderr, "[coop] view2: clone joyid is not 1 (pad 1 not claimed): skip\n"); return; }
    if (!ok(v1, 0x320) || rd32(v1) != VT_CVIEW) { fprintf(stderr, "[coop] view2: default view is not a CView: skip\n"); return; }
    if (rd32(PAD1 + 0x67C) != 0) { fprintf(stderr, "[coop] view2: pad 1 already has a view: skip\n"); return; }
    uint32_t cam1 = rd32(v1 + 0x318);

    /* A1: the core of func_002CFF24 without the store to mgr+0xC238 (and without set_joyid(.., 0)) */
    uint32_t v2 = v2_spawn(c, "A1 view", 0x9634E0u, 0x006A4D74u, 477);
    if (!v2) return;
    if (!ok(v2, 0x8A00) || rd32(v2) != VT_CVIEW || v2 == v1) {
        fprintf(stderr, "[coop] view2: A1 gave 0x%08X vt 0x%08X (default 0x%08X), not a new CView: stop\n", v2, ok(v2, 4) ? rd32(v2) : 0, v1);
        return;
    }
    v2_hold(v2);
    int n1 = 0; int listed = in_render_list(v2, &n1);
    uint8_t f2ca = vm_base[v2 + 0x2CA];
    fprintf(stderr, "[coop] view2: A1 v2 0x%08X vt 0x%08X ref %u | +2CA %u +288 0x%08X joyid %d +64 %d cam 0x%08X | render list head 0x%08X n=%d v2 listed %d | array count %d\n",
            v2, rd32(v2), rd32(v2 + 4), f2ca, rd32(v2 + 0x288), (int)rd32(v2 + 0x30C), (int)rd32(v2 + 0x64), rd32(v2 + 0x318), rd32(RLIST), n1, listed, (int)rd32(0xA33270u));

    /* A4: out of the render list, the way CView::vf18 leaves it (func_0035EA8C, then null the array slot),
     * and +0x2CA cleared so a later vf18 does not unlink it a second time (func_0035EA8C on a view that
     * is not linked would overwrite the list head). */
    if (listed) {
        v2_call(c, 0x0035EA8Cu, RMGR, v2, 0);
        int idx = (int)rd32(v2 + 0x64);
        uint32_t arr = rd32(RARRAY);
        if (idx >= 0 && idx < (int)rd32(0xA33270u) && ok(arr + 4 * (uint32_t)idx, 4) && rd32(arr + 4 * (uint32_t)idx) == v2 + 0x60) { wr32(arr + 4 * (uint32_t)idx, 0); wr32(v2 + 0x64, 0xFFFFFFFFu); }
        else fprintf(stderr, "[coop] view2: A4 array slot %d (arr 0x%08X) does not hold v2+0x60: left alone\n", idx, arr);
        vm_base[v2 + 0x2CA] = 0;
        int n2 = 0; int still = in_render_list(v2, &n2);
        fprintf(stderr, "[coop] view2: A4 removed: head 0x%08X n=%d still listed %d\n", rd32(RLIST), n2, still);
        if (still || rd32(RLIST) != v1) { fprintf(stderr, "[coop] view2: A4 render list not back to {default}: stop\n"); g_v2 = v2; return; }
    } else if (f2ca) {
        fprintf(stderr, "[coop] view2: A4 +2CA set but v2 not in the render list: stop\n"); g_v2 = v2; return;
    }
    g_v2 = v2;

    /* A2: register on pad 1 */
    uint32_t p0 = rd32(PAD0 + 0x67C);
    v2_call(c, 0x0043E250u, v2, 1, 0);
    fprintf(stderr, "[coop] view2: A2 set_joyid(v2, 1): joyid %d pad1 views 0x%08X/0x%08X pad0 views 0x%08X (was 0x%08X)\n",
            (int)rd32(v2 + 0x30C), rd32(PAD1 + 0x67C), rd32(PAD1 + 0x680), rd32(PAD0 + 0x67C), p0);
    if (rd32(PAD1 + 0x67C) != v2 || rd32(PAD0 + 0x67C) != p0) { fprintf(stderr, "[coop] view2: A2 pad lists not as expected: stop before the camera\n"); return; }

    /* A3: CPo::vf75's body (0x28FB0C) with a null check, then func_00086B20(cam2, v2) */
    uint32_t cam2 = v2_spawn(c, "A3 camera", 0x9637A0u, 0x006A6B50u, 0);
    if (!cam2) return;
    if (!ok(cam2, 0x350) || rd32(cam2) != VT_CCMSTD) {
        fprintf(stderr, "[coop] view2: A3 cam 0x%08X vt 0x%08X is not a CCmStandard: not bound (default cam now 0x%08X, was 0x%08X)\n", cam2, ok(cam2, 4) ? rd32(cam2) : 0, rd32(v1 + 0x318), cam1);
        return;
    }
    v2_hold(cam2);
    uint32_t pre108 = rd32(cam2 + 0x108), v1cam_mid = rd32(v1 + 0x318);
    v2_call(c, 0x00076D14u, cam2, cl, 0);
    v2_call(c, 0x00086B20u, cam2, v2, 0);
    g_cam2 = cam2;
    fprintf(stderr, "[coop] view2: A3 cam2 0x%08X vt 0x%08X | +108 0x%08X -> 0x%08X +11C 0x%08X (clone 0x%08X) +114 0x%08X | v2 cam 0x%08X | default view cam 0x%08X -> 0x%08X -> 0x%08X\n",
            cam2, rd32(cam2), pre108, rd32(cam2 + 0x108), rd32(cam2 + 0x11C), cl, rd32(cam2 + 0x114), rd32(v2 + 0x318), cam1, v1cam_mid, rd32(v1 + 0x318));
    if (rd32(v1 + 0x318) != cam1) fprintf(stderr, "[coop] view2: WARNING the default view's camera changed (0x%08X -> 0x%08X)\n", cam1, rd32(v1 + 0x318));
    int n3 = 0; in_render_list(0, &n3);
    g_view2_ready = 1;
    fprintf(stderr, "[coop] view2: done | render list head 0x%08X n=%d array %d\n", rd32(RLIST), n3, (int)rd32(0xA33270u));
}

static void view2_log(uint32_t cl)
{
    uint32_t v2 = g_v2, cam2 = g_cam2;
    if (!v2 || ms_now_c() - g_view2_ms < 1000u) return;
    g_view2_ms = ms_now_c();
    if (!ok(v2, 0x320) || rd32(v2) != VT_CVIEW) { fprintf(stderr, "[coop] view2 v2 0x%08X lost its vtable (0x%08X): dropped\n", v2, ok(v2, 4) ? rd32(v2) : 0); g_view2_ready = 0; g_v2 = 0; g_cam2 = 0; return; }
    float ex = rdf(v2 + 0xA0), ey = rdf(v2 + 0xA4), ez = rdf(v2 + 0xA8);
    float cx = cl ? rdpos(cl, 0) : 0, cy = cl ? rdpos(cl, 1) : 0, cz = cl ? rdpos(cl, 2) : 0;
    float dx = ex - cx, dy = ey - cy, dz = ez - cz;
    int n = 0; in_render_list(0, &n);
    int cam_ok = cam2 && ok(cam2, 0x350) && rd32(cam2) == VT_CCMSTD;
    fprintf(stderr, "[coop] view2 eye (%.0f,%.0f,%.0f) clone (%.0f,%.0f,%.0f) d %.0f | cam2 0x%08X vol 0x%08X subj 0x%08X view 0x%08X | pad1 views 0x%08X | render head 0x%08X n=%d\n",
            ex, ey, ez, cx, cy, cz, sqrtf(dx * dx + dy * dy + dz * dz), cam2,
            cam_ok ? rd32(cam2 + 0x114) : 0, cam_ok ? rd32(cam2 + 0x11C) : 0, cam_ok ? rd32(cam2 + 0x108) : 0,
            rd32(PAD1 + 0x67C), rd32(RLIST), n);
}

/* ---- split screen M2: A-alt top/bottom (docs/coop/SPLIT_SCREEN.md section 5), PS3RECOMP_COOP_SPLIT=1 ----
 * One view per frame: even frames as the game draws them (v1), odd frames with the render list = {v2}
 * and the default view = v2; the backend puts each flip into its half of a persistent image.
 *
 * Hook point: the frame's render driver func_002D07CC(mgr), called once a frame by func_001DB544
 * (0x1DB7BC) on the game thread. What reads the default view for gameplay ran before it in the same
 * frame -- hero stick (CPo::get_VIEW), cameras, pads -- and so did the streaming focus publish
 * (func_002A64E4 at 0x1DB7A4), so swapping only around this call leaves hero 1's logic and the focus
 * on P1. Inside it everything follows the list head: visibility, LOD, shadows, shadow lights,
 * reflection, the passes. func_002CFF24 at its start returns at once while [mgr+0xA7EC] != 0 (checked),
 * so it never replaces the swapped default view. This frame's flip comes after it on the same thread
 * (func_000D5AC0 at 0x1DB80C -> 0x1335DC -> 0x132610 -> 0x5DD898 -> _cellGcmSetFlipCommand), which
 * reads g_rsx_split_view (fork, cellGcmSys.c) and writes it into its FIFO flip marker, so the RSX
 * thread sees the tag in FIFO order. PS3RECOMP_COOP_SPLIT_LAG=n (0..3, default 0) tags each flip with
 * the view of the render n frames earlier, in case the frame turns out to be presented later than
 * the driver that built it (P1 showing in the bottom half means LAG=1). */
#define RLIST_TAIL  0xA32EC4u     /* [mgr+0xC244] render list tail */
#define RDEFER      0xA32EC8u     /* [mgr+0xC248] deferred list (link +0x2FC) */
#define RGUARD      0xA3146Cu     /* [mgr+0xA7EC]: func_002CFF24 returns at once while nonzero */
extern volatile int g_rsx_split_view;   /* fork, libs/video/cellGcmSys.c: -1 none, else the half */
static int g_split_on, g_split_lag, g_split_k;
static int8_t g_split_hist[4] = { -1, -1, -1, -1 };
static uint32_t g_split_seq, g_split_n[2], g_split_held, g_split_ms;
static const char* g_split_why;
static __thread int t_in_rdrv;

/* ---- what the renderer really drew with (live check of the first test's "both halves are the same
 * shot") ----
 * The draw lists come from the ec5f job (port/ec5f_native.c), whose input block carries the view-
 * projection (IN+0x80) and the camera-relative origin (IN+0xC0). A view's origin is its +0x170
 * (func_0044104C, run by CView::vf28 from CView::set_matrix 0x441538 whenever its camera moves it).
 * The game side publishes both views' origins every frame; every camera-relative type-0 ec5f job is
 * counted as v1's, v2's or neither's by its origin, and the wrap prints the counts every 5 s:
 * alternating v1/v2 jobs mean the draw lists follow the swap and a same picture in both halves is
 * downstream of them; v1 only means the camera reaches the jobs by another road than the render list.
 * Off by default (the split is verified); PS3RECOMP_COOP_SPLIT_PROBE=1 turns it on. */
volatile int g_coop_split_probe;
static float g_split_org[2][3];
static volatile uint32_t g_split_jobs[3];
static volatile uint32_t g_split_odd_bits[4];      /* last neither-origin seen, raw floats */
static inline float be_f(const uint8_t* p) { uint32_t u = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; float f; memcpy(&f, &u, 4); return f; }
void coop_split_probe_ec5f(const uint8_t* in)
{
    const uint8_t* in1 = in + 0x380;
    if ((in1[4] | in1[5] | in1[6] | in1[7]) != 0 || !in1[0x178]) return;   /* type 0, camera-relative */
    const float x = be_f(in + 0xC0), y = be_f(in + 0xC4), z = be_f(in + 0xC8);
    int who = 2;
    for (int v = 0; v < 2; v++) {
        const float dx = x - g_split_org[v][0], dy = y - g_split_org[v][1], dz = z - g_split_org[v][2];
        if (dx * dx + dy * dy + dz * dz < 1.0f) { who = v; break; }
    }
    __atomic_fetch_add(&g_split_jobs[who], 1u, __ATOMIC_RELAXED);
    if (who == 2) { memcpy((void*)&g_split_odd_bits[0], in + 0xC0, 12); }
}

/* Both views at the halves' shape. The SetFov wrap (ppu_native.cpp) forces PS3RECOMP_ASPECT into a
 * view's tangents, but only on a SetFov call for that view: v1 gets them from the game's own calls,
 * v2 -- out of the CView array, so no CView::vf24 (which is what calls SetFov every frame) -- may
 * never get one and keep the tangents it was born with, a 16:9 camera drawn into a wide half. So
 * every frame, before the render, a view whose tan_x/tan_y is off the wanted shape by more than
 * 0.5% gets SetFov(view, its own FOV) through the wrap, which recomputes it once. */
static float g_split_aspect = -1.0f;
static uint32_t g_split_fov_fix[2];
static void split_fix_aspect(ppu_context* c, int which, uint32_t v)
{
    if (g_split_aspect < 0.0f) {
        const char* e = getenv("PS3RECOMP_ASPECT");
        double a = e ? atof(e) : 0.0;
        const char* sep = e ? strpbrk(e, ":/xX") : NULL;
        if (sep && atof(sep + 1) > 0) a /= atof(sep + 1);
        g_split_aspect = a > 0.5 && a < 8.0 ? (float)a : 16.0f / 9.0f;
    }
    if (!v || !ok(v, 0x2B0) || rd32(v) != VT_CVIEW) return;
    const float tx = rdf(v + 0x2A8), ty = rdf(v + 0x2AC), fov = rdf(v + 0x29C);
    if (!(ty > 0.0f) || !(fov > 0.0f) || fabsf(tx / ty - g_split_aspect) < 0.005f * g_split_aspect) return;
    if (g_split_fov_fix[which]++ < 4)
        fprintf(stderr, "[coop] split: view %d 0x%08X tan_x/tan_y %.4f (aspect field %.4f, fov %.1f deg), wanted %.4f: SetFov again\n",
                which + 1, v, tx / ty, rdf(v + 0x2A4), fov * 57.29578f, g_split_aspect);
    ppu_context saved = *c;
    c->gpr[3] = v; c->fpr[1] = (double)fov;
    coop_call_addr(c, 0x0043E370u);
    *c = saved;
}

/* NULL when this frame may be drawn through v2, else why not */
static const char* split_check(uint32_t v1, uint32_t v2)
{
    if (!g_view2_ready || !v2) return "no v2 yet";
    if (!ok(v2, 0x8A00) || rd32(v2) != VT_CVIEW) return "v2 lost its vtable";
    if (rd32(PAD1 + 0x67C) != v2 || (int)rd32(v2 + 0x30C) != 1) return "v2 is no longer pad 1's view";
    if (!ok(v1, 0x320) || rd32(v1) != VT_CVIEW || v1 == v2) return "the default view is not a CView";
    if (rd32(RLIST) != v1 || rd32(RLIST_TAIL) != v1 || rd32(v1 + 0x2F4) != 0) return "the render list is not {default view}";
    if (rd32(RDEFER) != 0) return "the deferred list is not empty";
    if (rd32(RGUARD) == 0) return "[mgr+0xA7EC] is 0: func_002CFF24 would make a new default view";
    return NULL;
}

/* ---- the menus per player (docs/coop/SPLIT_MENU.md, SPLIT_UI.md), PS3RECOMP_COOP_MENU2 ----
 * CHeroGunSkill::vf8 opens the power menu with func_001BADB8(record, -1), CHero::vf83 the pause menu
 * (688, on START of the hero's own pad, IS_PAUSE_ENABLED +0x1F06), vt_008DED60::vf1 688 on START of
 * the pad at its +4. func_001BADB8 finds the one CMenu of that record and activates it (CUno::vf75 ->
 * CMenu::vf77). A CMenu with IS_PAUSE_MENU (+0x350) sets the world clock's pause factor there (slot 3
 * = 0.0 through func_00084A90, func_001B8C94), pauses the sound, hides the HUD and lights the pause
 * background; its focus goes to pad [+0x348]; it draws in every frame, so in both halves.
 * M1 owner: whose gun / hero / pad asked is the owner; the other player's ask for a menu one player has
 *    open is refused (for the pause menu it means "both want the pause": the world stops until it
 *    closes). Menus that an owned menu pushes or switches to (its script runs the activation) and
 *    sub-menus that would pause belong to the same owner (their own entry).
 * M2 pad: CMenu::vf77 gives an owned menu and its sub-menus the owner's joyid before the focus is taken.
 * M3 clock: IS_PAUSE_MENU is cleared before the activation (no pause, no sound pause, no hidden HUD);
 *    the clock factors an owned menu's own script writes (native 0x948) get what the rest of the game
 *    last asked for that slot instead, and that is written back when the last owned menu closes
 *    (BUG_HUNT.md H6: a pause or slow motion from elsewhere is no longer eaten). Both players in a menu
 *    that would pause: the world clock (slot 3) and the sound pause, as the game's own pause.
 *    PS3RECOMP_COOP_PAUSE=global leaves every non-power menu to the game (the classic global pause).
 * M4 loadout: S+0x1C0 (15 slots) holds P2's own copy around P2's gun and while P2's power menu is open.
 * M5 render: CUno::vf43 (one widget's draw, for the view in r4) is skipped for an owned menu's widgets
 *    on the other player's view. */
#define SAVE_S        0x9F7620u
#define LOADOUT_OFF   0x1C0u
#define LOADOUT_N     15u
#define VT_CMENU      0x8DF658u
#define VT_CRADIAL    0x8E3590u
#define CLOCK         0x9BFC70u
#define SOUND_MGR     0xA251E0u   /* func_00316C78 / func_00316A9C (mgr, 7): the pause menu's sound pause / resume */
static uint32_t g_m2_slot_mask = (1u << 3) | (1u << 11) | (1u << 14);
static int g_m2_loadout_on = 1, g_m2_hide_on = 1;
static int g_pause2_on = 1;       /* PS3RECOMP_COOP_PAUSE=split (default) / global */
static uint8_t g_lo_p2[LOADOUT_N * 4]; static int g_lo_p2_have;
static int g_lo_in = 1;           /* whose loadout S holds now */
static __thread uint32_t t_gun_owner;
static __thread int t_in_gun;
static volatile uint32_t g_m2_v1; static volatile int g_m2_cur_k;   /* set by on_render_driver */
static int g_remote_on, g_remote_alt, g_alt_broken;                /* the online stream (further down) */
static float g_clk_other[19];     /* per clock slot, the last factor asked from outside the owned menus */
static uint32_t g_clk_reapply;    /* slots an owned menu's writes were replaced in: written back at the end */
static int g_m2_frozen;           /* both players in a pausing menu: the world clock and the sound paused by us */
static __thread int t_clock_own;  /* our own clock writes pass the hook untouched */

static int menu_record(uint32_t m) { uint32_t r = ok(m, 0x18) ? rd32(m + 0x14) : 0; return ok(r, 0x14) ? (int)rd32(r + 0x10) : -1; }
static int is_cmenu(uint32_t m) { return ok(m, 0x370) && rd32(m) == VT_CMENU; }
static int is_power_menu(uint32_t m) { int id; return is_cmenu(m) && ((id = menu_record(m)) == 690 || id == 691); }
/* CUno +0x30E: CUno::vf75 sets it on activation [code]; +0x2C4 (the other half of IS_TRIGGERED) reads
 * 1 on both menus while closed [measured 12/11], so it is not an open test */
/* pad focus [code: func_0018A1C0 / func_0018A11C]: pad +0x610 points at 7 slots by priority; the highest
 * non-zero slot is the focus (+0x600) and gets the pad in its +4, every other holder reads the null pad
 * 0xA065F0. The hero holds slot 0 with hero+0x2B0 (so hero+0x2B4 is the pad it reads, CPo::vf79); a CMenu
 * takes slot 4 with m+0x314 on pad [m+0x348] at activation (func_001B88D8) and lets it go on the pad
 * [m+0x348] names at deactivation (func_001B8820, only if the slot still holds m+0x314). A joyid
 * changed while the menu holds the focus leaves the slot behind: that pad's hero reads the null pad
 * for good (P2 "only moves the camera", /tmp/coop_host_live.log 12/11 after P2's START). */
#define PAD_STRIDE 0x690u
#define NULL_PAD   0xA065F0u
static uint32_t pad_slot(int p, int pri)
{
    const uint32_t pad = PAD0 + (uint32_t)p * PAD_STRIDE;
    const uint32_t a = ok(pad, 0x614) ? rd32(pad + 0x610) : 0;
    return ok(a, 28) ? rd32(a + 4u * (uint32_t)pri) : 0;
}
static int menu_focus_pad(uint32_t m) { for (int p = 0; p < 2; p++) if (m && pad_slot(p, 4) == m + 0x314u) return p; return -1; }
/* open = activated (+0x30E) or still holding a pad's focus: an entry is not dropped (and its joyids not
 * put back) while the menu could still release the focus on the pad it took it on */
static int menu_is_open(uint32_t m) { return ok(m, 0x370) && (vm_base[m + 0x30E] != 0 || menu_focus_pad(m) >= 0); }
/* an entry is open while its menu is, or while a CMenu activated under it still is: 688 hands over to
 * its page within 12 ms (+0x30E 0, keeping pad focus as the page's input root) and the page stays up
 * [measured: runs/coopui_234401 step02.png after "menu 688 of P2 closed (game closed it) after 12 ms"] */
/* CMenus between their vf77 (activated) and vf78 (deactivated). 688 runs both from its own show/hide
 * (lr 0x425818 / 0x425138) with +0x30E staying 0 the whole time [measured: runs/coopui_000020 trace], so
 * +0x30E is not "open" for it; this set is */
#define ACT_MAX 24
static volatile uint32_t g_act[ACT_MAX];
static int act_has(uint32_t m) { for (int i = 0; i < ACT_MAX; i++) if (m && g_act[i] == m) return 1; return 0; }
static void act_add(uint32_t m) { if (act_has(m)) return; for (int i = 0; i < ACT_MAX; i++) if (!g_act[i]) { g_act[i] = m; return; } }
static void act_del(uint32_t m) { for (int i = 0; i < ACT_MAX; i++) if (g_act[i] == m) g_act[i] = 0; }
static void act_reset(void) { for (int i = 0; i < ACT_MAX; i++) g_act[i] = 0; }
static int cmenu_up(uint32_t m) { return is_cmenu(m) && (vm_base[m + 0x30E] || act_has(m)); }
static int m2_kid_open(const m2_entry* e)
{
    for (int k = 0; k < e->nkids; k++) if (cmenu_up(e->kids[k])) return 1;
    return 0;
}
static int m2_open(const m2_entry* e) { return e->menu && (cmenu_up(e->menu) || m2_kid_open(e)); }
static int player_of(uint32_t h) { return h && h == g_hero ? 1 : h && h == g_puppet_ref ? 2 : 0; }
static int pad_player(uint32_t pad)
{
    if (!pad) return 0;
    if (g_hero && ok(g_hero, 0x2B8) && rd32(g_hero + 0x2B4) == pad) return 1;
    if (g_puppet_ref && ok(g_puppet_ref, 0x2B8) && rd32(g_puppet_ref + 0x2B4) == pad) return 2;
    return pad == PAD0 ? 1 : pad == PAD1 || pad == SHADOW_PAD ? 2 : 0;
}
/* the player who has a power menu open, 0 = none (one player at a time: clock and loadout are one) */
static int m2_power_owner(void) { for (int i = 0; i < M2_MAX; i++) if (g_m2[i].menu && g_m2[i].owner && g_m2[i].power) return g_m2[i].owner; return 0; }
static int m2_find(uint32_t m) { for (int i = 0; i < M2_MAX; i++) if (m && g_m2[i].menu == m) return i; return -1; }
static int m2_any_open(void) { for (int i = 0; i < M2_MAX; i++) if (g_m2[i].menu && g_m2[i].owner) return 1; return 0; }
static int m2_new(uint32_t m, int owner, int rec)
{
    for (int i = 0; i < M2_MAX; i++) {
        if (g_m2[i].menu) continue;
        memset(&g_m2[i], 0, sizeof g_m2[i]);
        g_m2[i].menu = m; g_m2[i].owner = owner; g_m2[i].rec = rec; g_m2[i].open_ms = ms_now_c();
        return i;
    }
    fprintf(stderr, "[coop] menu2: %d menus owned already: menu %d 0x%08X left to the game\n", M2_MAX, rec, m);
    return -1;
}
/* IS_PAUSE_MENU off before CMenu::vf77 tests it, kept to put back */
static void m2_unpause(m2_entry* e)
{
    const uint32_t m = e->menu;
    if (e->pause_cleared || !vm_base[m + 0x350]) return;
    e->pause_saved = vm_base[m + 0x350]; vm_base[m + 0x350] = 0; e->pause_cleared = 1; e->pausey = 1;
}

static void lo_dump(char* b, size_t n, const uint8_t* p)
{
    size_t o = 0;
    for (uint32_t i = 0; i < LOADOUT_N && o + 4 < n; i++) {
        int32_t v; memcpy(&v, p + 4 * i, 4); v = (int32_t)__builtin_bswap32((uint32_t)v);
        o += (size_t)snprintf(b + o, n - o, "%d%s", v, i + 1 < LOADOUT_N ? " " : "");
    }
}
/* docs/coop/P2_POWERS.md: P2's own power set (PS3RECOMP_COOP_P2_POWERS = auto|cole|ice|fire).
 * S+0x40+4p is power p's flag word [code: func_00124B38]: bits 0x1/0x2/0x4 all set = owned (saved, masked
 * with 0x27 by the serializer func_0012591C), 0x8 = on whatever the rest says, 0x10 = off (both runtime only:
 * the serializer drops them). The karma side of a power is the static table 0x6EDAF8[p]: 4..6 the hero side
 * (Kuo's ice), 0..2 the infamous side (Nix's fire), 3 either. While S holds P2's loadout (lo_use), it also
 * holds P2's flags: the package forced on (0x8), the other side forced off (0x10), the rest as P1's. */
#define PFLAGS_OFF  0x40u
#define PFLAGS_N    48u           /* powerk 0..47: bolts, blasts, grenades, rockets, the R2 group; 48+ have no side */
#define KARMA_REQ   0x6EDAF8u     /* ELF rodata: int per powerk */
#define AMMO_NAMES  0x9833FCu     /* char* per powerk */
static int g_p2pow;               /* 0 = P1's set, 1 = ice, 2 = fire */
static uint8_t g_pf_p1[PFLAGS_N * 4], g_pf_w[PFLAGS_N * 4];
static int g_pf_in;               /* S's flags are P2's (g_pf_p1 holds P1's, g_pf_w what was written) */
static uint32_t g_pf_merged;      /* flag bits the game set or cleared while P2's were in, handed to P1's */
static const char* powerk_name(int p)
{
    static char b[24];
    const uint32_t a = p >= 0 && p < 96 ? rd32(AMMO_NAMES + 4u * (uint32_t)p) : 0;
    if (!ok(a, 1)) { snprintf(b, sizeof b, "#%d", p); return b; }
    size_t n = 0; while (n + 1 < sizeof b && ok(a + n, 1) && vm_base[a + n] >= 0x20 && vm_base[a + n] < 0x7F) { b[n] = (char)vm_base[a + n]; n++; }
    b[n] = 0;
    return b;
}
/* 1 = P2's package (on), -1 = the other side (off), 0 = no side */
static int p2pow_side(int p)
{
    const int32_t r = (int32_t)rd32(KARMA_REQ + 4u * (uint32_t)p);
    if (!g_p2pow || r < 0 || r > 6 || r == 3) return 0;
    return (r > 3) == (g_p2pow == 1) ? 1 : -1;
}
/* P2's flag word from P1's */
static uint32_t p2pow_flags(int p, uint32_t f)
{
    const int s = p2pow_side(p);
    return s > 0 ? (f & ~0x10u) | 0xFu : s < 0 ? (f & ~0xFu) | 0x10u : f;
}
/* the karma range S+0x24/+0x28 (floats; S+0x20, the karma now, is kept and only watched): func_00124B38
 * reports bit 0x1 off for a side outside the range, so P2's range reaches P2's side's end. P2's karma now at
 * the end of its side was tried and dropped: the power menu's script then swapped Firepool/Firebird out of
 * P2's loadout for the class defaults (P2_POWERS.md 5) */
static uint32_t g_kr_p1[3], g_kr_w[3];
static void pf_in(void)
{
    uint8_t* s = vm_base + SAVE_S + PFLAGS_OFF;
    memcpy(g_pf_p1, s, sizeof g_pf_p1);
    for (uint32_t p = 0; p < PFLAGS_N; p++) wr32(SAVE_S + PFLAGS_OFF + 4 * p, p2pow_flags((int)p, rd32(SAVE_S + PFLAGS_OFF + 4 * p)));
    memcpy(g_pf_w, s, sizeof g_pf_w);
    for (int i = 0; i < 3; i++) {
        g_kr_p1[i] = rd32(SAVE_S + 0x20u + 4u * (uint32_t)i);
        float f; memcpy(&f, &g_kr_p1[i], 4);
        if (i == 1 && g_p2pow == 2 && f > -3200.0f) f = -3200.0f;
        if (i == 2 && g_p2pow == 1 && f < 3200.0f) f = 3200.0f;
        memcpy(&g_kr_w[i], &f, 4); wr32(SAVE_S + 0x20u + 4u * (uint32_t)i, g_kr_w[i]);
    }
    g_pf_in = 1;
}
/* P1's flags back; a bit the game itself changed meanwhile (a story unlock, the "new" mark) goes to P1's */
static void pf_out(void)
{
    for (uint32_t p = 0; p < PFLAGS_N; p++) {
        uint32_t p1, w; memcpy(&p1, g_pf_p1 + 4 * p, 4); memcpy(&w, g_pf_w + 4 * p, 4);
        p1 = __builtin_bswap32(p1); w = __builtin_bswap32(w);
        const uint32_t cur = rd32(SAVE_S + PFLAGS_OFF + 4 * p), chg = cur ^ w;   /* against what we wrote: only the game's */
        if (chg && g_pf_merged++ < 16) fprintf(stderr, "[coop] p2powers: the game changed %s's flags 0x%02X -> 0x%02X while P2's were in: kept for P1 (0x%02X -> 0x%02X)\n",
                                                powerk_name((int)p), w, cur, p1, (p1 & ~chg) | (cur & chg));
        wr32(SAVE_S + PFLAGS_OFF + 4 * p, (p1 & ~chg) | (cur & chg));
    }
    for (int i = 0; i < 3; i++) {   /* the game's own change of the karma meanwhile goes to P1's */
        const uint32_t cur = rd32(SAVE_S + 0x20u + 4u * (uint32_t)i);
        if (cur != g_kr_w[i] && g_pf_merged++ < 16) fprintf(stderr, "[coop] p2powers: the game changed karma S+0x%02X while P2's was in: kept for P1\n", 0x20 + 4 * i);
        wr32(SAVE_S + 0x20u + 4u * (uint32_t)i, cur != g_kr_w[i] ? cur : g_kr_p1[i]);
    }
    g_pf_in = 0;
}
/* the button class of power p on hero h's gun: [gun+0x91C+4p]+0x14, what func_001624E4 returns; -1 = no handler */
static int power_class(uint32_t h, int p)
{
    const uint32_t m = ok(h, 0x380) ? rd32(h + 0x378) : 0, gun = ok(m, 0x38) ? rd32(m + 0x34) : 0;
    const uint32_t hd = ok(gun, 0x91C + 4u * 96u) ? rd32(gun + 0x91C + 4u * (uint32_t)p) : 0;
    return ok(hd, 0x18) ? (int)rd32(hd + 0x14) : -1;
}
/* P2's first loadout from P1's. A slot keeps its button: a power is only swapped for one of the same button
 * class (the power menu shows a slot empty when the class does not match, measured). A neutral power gives way
 * to the package's named elemental power of its class; a power of the other side to any package power of its
 * class, else to a neutral power P1 owns of that class. */
static void p2pow_loadout(uint8_t* lo)
{
    static const int ice[] = { 16, 26, 37, 43, 44, 13, 24, 33, 2, 3, 40 }, fire[] = { 27, 45, 47, 46, 15, 18, 36, 35, 22, 4, 6 };
    const int* pk = g_p2pow == 1 ? ice : fire; const int npk = g_p2pow == 1 ? 11 : 11, named = g_p2pow == 1 ? 5 : 2;
    char cls[200]; size_t o = 0;
    for (int p = 0; p < (int)PFLAGS_N + 12 && o + 12 < sizeof cls; p++) { const int c = power_class(g_hero, p); if (c >= 0) o += (size_t)snprintf(cls + o, sizeof cls - o, "%d:%d ", p, c); }
    fprintf(stderr, "[coop] p2powers: button class per power (P1's gun) %s\n", cls);
    for (uint32_t i = 0; i < LOADOUT_N; i++) {
        uint32_t v; memcpy(&v, lo + 4 * i, 4); const int32_t p = (int32_t)__builtin_bswap32(v);
        if (p < 0 || p >= (int32_t)PFLAGS_N) continue;
        const int c = power_class(g_hero, p), s = p2pow_side(p);
        if (c < 0 || s > 0) continue;
        int to = -1;
        for (int k = 0; k < (s < 0 ? npk : named) && to < 0; k++) if (pk[k] != p && power_class(g_hero, pk[k]) == c) to = pk[k];
        for (int q = 0; s < 0 && to < 0 && q < (int)PFLAGS_N; q++)
            if (!p2pow_side(q) && power_class(g_hero, q) == c && (rd32(SAVE_S + PFLAGS_OFF + 4u * (uint32_t)q) & 7u) == 7u) to = q;
        if (to < 0) continue;
        v = __builtin_bswap32((uint32_t)to); memcpy(lo + 4 * i, &v, 4);
    }
}
/* S+0x200+64i: slot i's recent powers {u32 data, s32 count, ...} [code]. func_00128C74 (set a slot) takes the
 * new power out of slot i's list (func_00621B90/621BEC) and puts it first (func_00621C48, while count <= 9);
 * func_00128F44 takes a slot's stand-in from it; native 0x4BE378 (func_00055EF8) hands it to the power menu's
 * script, which shows each button's first power it accepts from this list, not the loadout, and writes what it
 * shows back into the loadout on close (P2_POWERS.md 6). Runtime only: func_0012591C saves S+0x1C0 and goes on
 * at S+0x5E0. It belongs to the loadout, so it is swapped with it. */
#define SLIST_OFF   0x200u
#define SLIST_SZ    64u
#define SLIST_MAX   10
static int32_t g_sl_other[LOADOUT_N][SLIST_MAX + 1];   /* the lists S does not hold now: [0] count (-1 none), powers */
static uint32_t g_sl_bad;
static int sl_get(uint32_t i, int32_t* l)
{
    const uint32_t b = SAVE_S + SLIST_OFF + SLIST_SZ * i, d = rd32(b);
    const int32_t n = (int32_t)rd32(b + 4);
    if (!ok(d, 4u * SLIST_MAX) || n < 0 || n > SLIST_MAX) {
        if (g_sl_bad++ < 4) fprintf(stderr, "[coop] p2powers: slot %u's recent-power list unreadable (data 0x%08X, count %d): shared by both players\n", i, d, n);
        return 0;
    }
    l[0] = n;
    for (int k = 0; k < n; k++) l[1 + k] = (int32_t)rd32(d + 4u * (uint32_t)k);
    return 1;
}
static void sl_put(uint32_t i, const int32_t* l)
{
    const uint32_t b = SAVE_S + SLIST_OFF + SLIST_SZ * i, d = rd32(b);
    wr32(b + 4, (uint32_t)l[0]);
    for (int k = 0; k < l[0]; k++) wr32(d + 4u * (uint32_t)k, (uint32_t)l[1 + k]);
}
static void sl_dump(char* b, size_t n, const int32_t* l)
{
    size_t o = (size_t)snprintf(b, n, "[");
    for (int k = 0; k < l[0] && o + 6 < n; k++) o += (size_t)snprintf(b + o, n - o, "%s%d", k ? " " : "", l[1 + k]);
    snprintf(b + o, n - o, "]");
}
/* P2's lists from P1's (S holds P1's): P2's power first, then P1's minus the other side's */
static void sl_init_p2(const uint8_t* lo2)
{
    char log[600]; size_t o = 0;
    for (uint32_t i = 0; i < LOADOUT_N; i++) {
        int32_t l[SLIST_MAX + 1], m[SLIST_MAX + 1];
        g_sl_other[i][0] = -1;
        if (!sl_get(i, l)) continue;
        uint32_t v; memcpy(&v, lo2 + 4 * i, 4); const int32_t p = (int32_t)__builtin_bswap32(v);
        int n = 0;
        if (p >= 0) m[1 + n++] = p;
        for (int k = 0; k < l[0] && n < SLIST_MAX; k++) {
            const int32_t q = l[1 + k];
            if (q == p || (q >= 0 && q < (int32_t)PFLAGS_N && p2pow_side(q) < 0)) continue;
            m[1 + n++] = q;
        }
        m[0] = n; memcpy(g_sl_other[i], m, sizeof m);
        if ((l[0] || n) && o + 64 < sizeof log) {
            char a[64], b[64]; sl_dump(a, sizeof a, l); sl_dump(b, sizeof b, m);
            o += (size_t)snprintf(log + o, sizeof log - o, " %u:%s->%s", i, a, b);
        }
    }
    fprintf(stderr, "[coop] p2powers: recent-power list per slot, P1's -> P2's:%s\n", o ? log : " all empty");
}
static void sl_swap(void)
{
    for (uint32_t i = 0; i < LOADOUT_N; i++) {
        int32_t cur[SLIST_MAX + 1];
        if (g_sl_other[i][0] < 0 || !sl_get(i, cur)) continue;   /* not a list we read: left shared */
        sl_put(i, g_sl_other[i]);
        memcpy(g_sl_other[i], cur, sizeof cur);
    }
}
/* S holds player p's loadout after this; P1's is the one the game owns and saves */
static void lo_use(int p)
{
    if (!g_m2_loadout_on || p == g_lo_in || !g_puppet_ref) return;
    uint8_t* s = vm_base + SAVE_S + LOADOUT_OFF;
    if (!g_lo_p2_have) {
        memcpy(g_lo_p2, s, sizeof g_lo_p2); g_lo_p2_have = 1;
        if (g_p2pow) {
            char a[160], b[160]; lo_dump(a, sizeof a, g_lo_p2); p2pow_loadout(g_lo_p2); lo_dump(b, sizeof b, g_lo_p2);
            fprintf(stderr, "[coop] p2powers: P2's loadout %s (P1's %s)\n", b, a);
        }
        sl_init_p2(g_lo_p2);
    }
    if (g_lo_in == 2 && g_pf_in) pf_out();
    uint8_t t[LOADOUT_N * 4];
    memcpy(t, s, sizeof t); memcpy(s, g_lo_p2, sizeof t); memcpy(g_lo_p2, t, sizeof t);   /* swap: the copy now holds the other one */
    sl_swap();
    g_lo_in = p;
    if (p == 2 && g_p2pow) pf_in();
}
/* S back to its resting holder: P2's while P2 has a power menu open, else P1's */
static int g_test_hold; static uint32_t g_test_hold_ms;   /* P2_POWERS.md test: S rests on P2's until the asked save is serialized */
static void lo_rest(void) { lo_use(m2_power_owner() == 2 || g_test_hold ? 2 : 1); }
/* CHeroGunSkill::get_CURRENT_POWERK (0x162154): the handler at +0x908, else +0x90C, gives it (+0x10), else +0x910 */
static int gun_powerk(uint32_t gun)
{
    if (!ok(gun, 0x914)) return -1;
    const uint32_t a = rd32(gun + 0x908), b = rd32(gun + 0x90C);
    if (a) return ok(a, 0x14) ? (int)rd32(a + 0x10) : -1;
    if (b) return ok(b, 0x14) ? (int)rd32(b + 0x10) : -1;
    return (int)rd32(gun + 0x910);
}
/* each player's power as it changes, after their gun's tick (the test reads these) */
static int g_pk_last[3] = { -1, -1, -1 }; static uint32_t g_pk_said;
static void p2pow_fired(uint32_t gun, int p)
{
    const int k = gun_powerk(gun);
    if (k == g_pk_last[p]) return;
    g_pk_last[p] = k;
    if (k >= 0 && g_pk_said++ < 200)
        fprintf(stderr, "[coop] p2powers: P%d power %d %s (side %s)\n", p, k, powerk_name(k),
                k >= (int)PFLAGS_N ? "-" : (int32_t)rd32(KARMA_REQ + 4u * (uint32_t)k) > 3 ? "ice/hero" : (int32_t)rd32(KARMA_REQ + 4u * (uint32_t)k) < 3 ? "fire/infamous" : "either");
}

/* The electricity ping (func_0016356C from the gun, [code]): func_0028A8D4(0xA111E0) writes the clock
 * time into the first of 4 pulse slots at +8 holding 0x80000000 (free) and broadcasts event 74; nothing
 * in it names a hero, so a ping showed in both views. A slot that turns busy inside a player's gun call
 * is that player's (logged). Hiding the other player's pulse slots for the length of each view's render
 * driver call changed nothing on screen [measured: runs/coopui_030253, the glow on the electricity
 * sources in both halves]: the pulse is consumed outside the draw (event 74 to the ping targets), so the
 * routing has to happen at the targets' effects; not done. */
#define PING_SYS 0xA111E0u
#define PING_FREE 0x80000000u
static uint32_t g_ping_val[4]; static int g_ping_own[4]; static uint32_t g_ping_said;
static void ping_snap(uint32_t* v) { for (int i = 0; i < 4; i++) v[i] = rd32(PING_SYS + 8 + 4 * i); }
static void ping_claim(const uint32_t* before, int p)
{
    for (int i = 0; i < 4; i++) {
        const uint32_t now = rd32(PING_SYS + 8 + 4 * i);
        if (now != before[i] && now != PING_FREE) {
            g_ping_val[i] = now; g_ping_own[i] = p;
            if (g_ping_said++ < 12) fprintf(stderr, "[coop] ping: P%d pulsed (slot %d, time %u)\n", p, i, now);
        }
    }
}
/* func_0028A380(sys) [code]: every 432 ticks ([sys+0x18] = next time) it measures every ping target's
 * distance from func_0028FC60(0) = the Po in pad 0's focus slot 0, i.e. P1, and the wave (radius growing
 * with the pulse's age, vt_008E23C0::vf2 0x28AAA4) lights a target when it reaches that distance. So P2's
 * pulse lit the sources around P1. While the newest live pulse is P2's, the measure runs with P2 in pad
 * 0's slot 0 for the length of the call (only read there, func_00189DC8; put back after), and a change of
 * owner forces a re-measure ([sys+0x18] = 0). */
static int g_ping_from;           /* the player the cached distances were measured from */
static int ping_newest_owner(void)
{
    int best = 0; uint32_t bt = 0;
    for (int i = 0; i < 4; i++) {
        const uint32_t v = rd32(PING_SYS + 8 + 4 * i);
        if (v == PING_FREE || v != g_ping_val[i] || !g_ping_own[i]) continue;
        if (!best || (int32_t)(v - bt) > 0) { best = g_ping_own[i]; bt = v; }
    }
    return best ? best : 1;
}
static __thread int t_in_ping;
static uint32_t g_ping_swaps;
static int on_ping_measure(ppu_context* x)
{
    if (t_in_ping || !g_puppet_ref || (uint32_t)x->gpr[3] != PING_SYS || coop_tid() != g_game_tid) return 0;
    const int want = ping_newest_owner();
    if (want != g_ping_from) { wr32(PING_SYS + 0x18, 0); g_ping_from = want; }
    const uint32_t a0 = rd32(PAD0 + 0x610), a1 = rd32(PAD1 + 0x610);
    const uint32_t s1 = ok(a1, 4) ? rd32(a1) : 0;
    if (want != 2 || !ok(a0, 4) || s1 != g_puppet_ref + 0x2B0u) return 0;   /* P2's hero must hold pad 1's slot 0 */
    const uint32_t s0 = rd32(a0);
    const uint64_t lr = x->lr;
    wr32(a0, s1);
    t_in_ping = 1; const int ran = coop_call_addr(x, 0x0028A380u); t_in_ping = 0;
    if (rd32(a0) == s1) wr32(a0, s0);
    if (!ran) return 0;
    x->lr = lr;
    if (g_ping_swaps++ < 4) fprintf(stderr, "[coop] ping: targets measured from P2 (newest pulse is P2's)\n");
    return 1;
}

/* The ping's glow per view [code]. The update (0x28AAA4) lights a target by calling its vf2 at
 * lr 0x28AD3C; an electricity source's (vt 0x8DBEB8, 0xF1C14) tail-calls func_000F1934(src, target, f1,
 * 0, 1), which takes the CLightningEmitter (class 341) under the source's particle system ([src+0x1C],
 * else the shared one at [0x9D6470]) and adds bolts to it (func_000F1658). Those bolts are the glow. They
 * draw per view: CParticleSystem::vf43 (0x2A5BBC, r4 = the view) calls each child emitter's vf13
 * (CLightningEmitter::vf13 0x2B91F4, list at +0x170, link +0x58). So the particle system a pulse lit is
 * remembered with the players whose pulse lit it (the target node's slot times equal to their pulse
 * slots), and its lightning emitters skip their vf13 in the other view for PS3RECOMP_COOP_PING_GLOW_MS. */
static int draw_view_k(uint32_t v);
#define PING_LIT_LR 0x0028AD3Cu
#define LIGHTNING_EMITTER_VT 0x008E3270u
#define GLOW_N 16
typedef struct { uint32_t ps, until, em[4]; int mask, nem; } glow_t;
static glow_t g_glow[GLOW_N];
static int g_glow_live;                       /* entries not yet expired: the draw hooks' fast path */
static uint32_t g_glow_ms = 3000, g_glow_said[3], g_glow_hidden[2], g_glow_drawn[2], g_glow_lit, g_glow_nem;
/* the players whose live pulse slot lit target t (node: +0..+0xC slot times, +0x10 target, next +0x1C) */
static int ping_target_mask(uint32_t t)
{
    uint32_t n = rd32(PING_SYS + 0x1C);
    for (int guard = 0; n && ok(n, 0x20) && guard < 4096; guard++, n = rd32(n + 0x1C)) {
        if (rd32(n + 0x10) != t) continue;
        int m = 0;
        for (int i = 0; i < 4; i++) {
            const uint32_t v = rd32(PING_SYS + 8 + 4 * i);
            if (v != PING_FREE && v == g_ping_val[i] && g_ping_own[i] && rd32(n + 4 * i) == v) m |= 1 << (g_ping_own[i] - 1);
        }
        return m;
    }
    return 0;
}
static glow_t* glow_find(uint32_t ps)
{
    const uint32_t now = ms_now_c();
    for (int i = 0; i < GLOW_N; i++) if (g_glow[i].ps == ps && (int32_t)(g_glow[i].until - now) > 0) return &g_glow[i];
    return NULL;
}
/* func_000F1934, observer: the lit source's particle system, once per lighting by the ping */
static int on_ping_light(ppu_context* x)
{
    if ((uint32_t)x->lr != PING_LIT_LR || !g_puppet_ref || !(g_split_on || g_remote_alt) || coop_tid() != g_game_tid) return 0;
    const uint32_t src = (uint32_t)x->gpr[3], tgt = (uint32_t)x->gpr[4];
    if (!ok(src, 0x20) || !rd32(src)) return 0;
    uint32_t ps = rd32(src + 0x1C); const int shared = ps == 0;
    if (shared) ps = rd32(0x009D6470u);
    const int m = ping_target_mask(tgt);
    if (!ps || !m || m == 3) return 0;       /* nobody's or both players': drawn in both views */
    const uint32_t now = ms_now_c();
    glow_t* g = glow_find(ps);
    if (!g) {
        int best = 0;
        for (int i = 0; i < GLOW_N; i++) if ((int32_t)(g_glow[i].until - g_glow[best].until) < 0) best = i;
        g = &g_glow[best]; memset(g, 0, sizeof *g); g->ps = ps;
    }
    g->mask |= m; g->until = (now + g_glow_ms) | 1u;
    g_glow_live = 1; g_glow_lit++;
    if (g_glow_said[m - 1]++ < 3)
        fprintf(stderr, "[coop] ping glow: P%s's pulse lit source 0x%08X (target 0x%08X) -> particle system 0x%08X%s, only in that view for %u ms\n",
                g->mask == 1 ? "1" : g->mask == 2 ? "2" : "1+2", src, tgt, ps, shared ? " (the shared one)" : "", g_glow_ms);
    return 0;
}
/* CParticleSystem::vf43 (ps, view), observer: the lit system's lightning emitters, read where they draw */
static int on_ps_draw(ppu_context* x)
{
    if (!g_glow_live) return 0;
    glow_t* g = glow_find((uint32_t)x->gpr[3]);
    if (!g) return 0;
    g->nem = 0;
    uint32_t e = rd32(g->ps + 0x170);
    for (int guard = 0; e && ok(e, 0x60) && guard < 64 && g->nem < 4; guard++, e = rd32(e + 0x58))
        if (rd32(e) == LIGHTNING_EMITTER_VT) g->em[g->nem++] = e;
    g_glow_nem = (uint32_t)g->nem;
    return 0;
}
/* CLightningEmitter::vf13 (emitter, view): skipped in the view of the player who did not pulse */
static int on_lightning_draw(ppu_context* x)
{
    if (!g_glow_live) return 0;
    const uint32_t e = (uint32_t)x->gpr[3], now = ms_now_c();
    int live = 0;
    glow_t* g = NULL;
    for (int i = 0; i < GLOW_N; i++) {
        if (!g_glow[i].ps || (int32_t)(g_glow[i].until - now) <= 0) continue;
        live = 1;
        for (int j = 0; j < g_glow[i].nem; j++) if (g_glow[i].em[j] == e) g = &g_glow[i];
    }
    if (!live) {                              /* the window is over: one line for it */
        fprintf(stderr, "[coop] ping glow: window over: %u lightings, %u lightning emitter(s) | draws kept out of P1's view %u (drawn there %u), out of P2's view %u (drawn there %u)\n",
                g_glow_lit, g_glow_nem, g_glow_hidden[0], g_glow_drawn[0], g_glow_hidden[1], g_glow_drawn[1]);
        g_glow_live = 0; g_glow_lit = 0; g_glow_hidden[0] = g_glow_hidden[1] = g_glow_drawn[0] = g_glow_drawn[1] = 0;
        return 0;
    }
    if (!g) return 0;
    const int k = draw_view_k((uint32_t)x->gpr[4]);
    if (k < 0) return 0;
    if (g->mask & (1 << k)) { g_glow_drawn[k]++; return 0; }
    g_glow_hidden[k]++;
    return 1;                                 /* vf13 returns nothing: skipping it draws nothing */
}

/* docs/AUTOPLAY_FINDINGS.md 1: the host stack overflowed 14 s after P2 died in water: the gun tick went
 * func_0016C38C -> 0x21D5B4 -> 0x257D78 -> 0x257068 -> func_00254ACC, and 0x254ACC called itself ~47 500
 * times [core]. 0x254ACC is a relax step over a node graph [code]: a node whose best edge is the one that
 * came in takes the cheapest edge ([e+0]+0x28 + [e+0xC]), stores cost (+0x28) and edge (+0x2C), and then
 * relaxes every node on its out list (+0x44, link +0x14). A cycle whose costs keep dropping (or a NaN
 * cost) never ends. Guard: the depth is measured from the guest stack (0x90 bytes a level); past 2048
 * levels the call returns at once (the node keeps the values it had) and one line names the node. */
static uint32_t g_relax_top, g_relax_cut;
static int on_relax(ppu_context* x)
{
    if (coop_tid() != g_game_tid) return 0;
    const uint32_t sp = (uint32_t)x->gpr[1];
    if (!g_relax_top || sp >= g_relax_top) { g_relax_top = sp; return 0; }
    if (g_relax_top - sp < 2048u * 0x90u) return 0;
    if (g_relax_cut++ < 8) {
        const uint32_t e = (uint32_t)x->gpr[4], n = ok(e, 8) ? rd32(e + 4) : 0;
        fprintf(stderr, "[coop] relax 0x00254ACC deeper than 2048 levels (a cycle in its graph): cut | edge 0x%08X node 0x%08X cost %.3f best 0x%08X | P2 hp %.1f\n",
                e, n, ok(n, 0x30) ? rdf(n + 0x28) : 0.0f, ok(n, 0x30) ? rd32(n + 0x2C) : 0,
                g_puppet_ref && ok(g_puppet_ref, 0x7C4) ? rdf(g_puppet_ref + 0x7C0) : 0.0f);
    }
    return 1;                                         /* void: the level returns as if nothing changed */
}

/* docs/AUTOPLAY_FINDINGS.md 3: the main thread looped for good in func_002D2150 (pad rumble patterns, from
 * the pad update 0x18B724) right after P1 closed the map, and with both players shooting [stacks]. Its
 * catch-up loop [code 0x2D224C..0x2D22D0], per node of the list at [o+12] (link +24), while the node's
 * next time [node+12] <= now ([0x9BFC74]):
 *     tab = [node+0]; idx = ([node+4] + 1) % (int)[tab]   (divw/mullw/subf)
 *     [node+4] = idx; [node+12] += fctiwz(f32 [tab + 12*idx + 0xC] * 1440 + 0.5)
 * The first guard read [tab] as a step count and summed the steps: [tab] is not a count on the tables the
 * game uses (it reads tab + 0x20, a pointer-sized value), so every shot and every landing had its
 * vibration cut [AUTOPLAY_FINDINGS.md round 2: 24 lines, tables 0x40125950 / 0x40125970]. Now the loop is
 * run here exactly as the game runs it, on copies, for up to 4096 rounds; only a node it does not finish
 * within them (next never passes now: zero-length or NaN steps) is ended, its end time [node+8] put in
 * the past, which the same function then removes. A normal pattern is left untouched. */
static uint32_t g_rumble_cut;
static int on_rumble(ppu_context* x)
{
    const uint32_t o = (uint32_t)x->gpr[3];
    if (!g_puppet_ref || !ok(o, 0x10) || rd32(o + 4) != 1) return 0;
    const int32_t now = (int32_t)rd32(0x9BFC74u);
    uint32_t node = rd32(o + 12);
    for (int k = 0; k < 64 && ok(node, 0x1C); k++, node = rd32(node + 24)) {
        if ((int32_t)rd32(node + 8) < now) continue;  /* over: the function removes it before the loop */
        int32_t next = (int32_t)rd32(node + 12), idx = (int32_t)rd32(node + 4);
        if (next > now) continue;
        const uint32_t tab = rd32(node);
        int r = 0, done = 0;
        for (; r < 4096; r++) {
            if (!ok(tab, 4)) { done = 1; break; }     /* the game would fault here anyway: not ours to judge */
            const int32_t cnt = (int32_t)rd32(tab);
            const int64_t i1 = (int64_t)idx + 1;
            idx = cnt ? (int32_t)(i1 - (i1 / cnt) * cnt) : (int32_t)i1;
            const uint32_t ea = tab + 12u * (uint32_t)idx + 0xCu;
            if (!ok(ea, 4)) { done = 1; break; }
            const float d = rdf(ea) * 1440.0f + 0.5f;
            const int32_t inc = d != d ? INT32_MIN : d >= 2147483647.0f ? INT32_MAX : d <= -2147483648.0f ? INT32_MIN : (int32_t)d;
            next = (int32_t)((uint32_t)next + (uint32_t)inc);
            if (next > now) { done = 1; break; }
        }
        if (done) continue;
        wr32(node + 8, (uint32_t)(now - 1));
        if (g_rumble_cut++ < 8)
            fprintf(stderr, "[coop] rumble pattern 0x%08X ([tab] 0x%08X) on 0x%08X does not catch up in 4096 steps (next %d, now %d): ended\n",
                    tab, ok(tab, 4) ? rd32(tab) : 0, o, (int)rd32(node + 12), (int)now);
    }
    return 0;
}

static int g_test_save;   /* PS3RECOMP_COOP_TEST_SAVE=1: one autosave asked while S holds P2's (P2_POWERS.md) */
/* the test's direct proof: with S on P2's, func_001261A8(T, S+0x20) fills the save thread's buffer (T+8, the
 * STATE file's bytes) as the next save would; its P1 fields are compared with P1's and P2's. Only while no save
 * op runs (T+0 == 0): the next real save fills the buffer again. */
#define SAVE_T 0x9F7F80u
static void p2pow_test_serialize(ppu_context* x)
{
    if (vm_base[SAVE_T] != 0 || g_lo_in != 2) { fprintf(stderr, "[coop] p2powers test: direct serialize skipped (save op state %u, S on P%d)\n", vm_base[SAVE_T], g_lo_in); return; }
    const uint32_t b = SAVE_T + 8;
    memset(vm_base + b, 0, 0x200);
    v2_call(x, 0x001261A8u, SAVE_T, SAVE_S + 0x20u, 0);
    int fl_p1 = 0, fl_p2 = 0, lo_p1 = 0, lo_p2 = 0;
    for (uint32_t p = 0; p < PFLAGS_N; p++) {
        uint32_t a; memcpy(&a, g_pf_p1 + 4 * p, 4); a = __builtin_bswap32(a) & 0x27u;
        const uint32_t f = rd32(b + 0x24 + 4 * p), w = rd32(SAVE_S + PFLAGS_OFF + 4 * p) & 0x27u;
        fl_p1 += f == a; fl_p2 += f == w && a != w;
    }
    for (uint32_t i = 0; i < LOADOUT_N; i++) {
        uint32_t a; memcpy(&a, g_lo_p2 + 4 * i, 4);   /* the copy holds P1's while S holds P2's */
        const uint32_t f = rd32(b + 0x1A4 + 4 * i), w = rd32(SAVE_S + LOADOUT_OFF + 4 * i);
        lo_p1 += f == __builtin_bswap32(a); lo_p2 += f == w && w != __builtin_bswap32(a);
    }
    const int kr_p1 = rd32(b + 4) == g_kr_p1[0] && rd32(b + 8) == g_kr_p1[1] && rd32(b + 12) == g_kr_p1[2];
    fprintf(stderr, "[coop] p2powers test: direct serialize with S on P2's -> karma %s (buffer %08X, P2's in S: %08X %08X) | buffer version %u | flags equal to P1's %d/%u (to P2's where they differ %d) | loadout equal to P1's %d/%u (to P2's where they differ %d) | %s\n",
            kr_p1 ? "P1's" : "NOT P1's", rd32(b + 4), rd32(SAVE_S + 0x20), rd32(SAVE_S + 0x24), rd32(b), fl_p1, PFLAGS_N, fl_p2, lo_p1, LOADOUT_N, lo_p2,
            kr_p1 && fl_p1 == (int)PFLAGS_N && lo_p1 == (int)LOADOUT_N ? "P1's: ok" : "NOT P1's: FAIL");
}
/* M1 + M4: CHeroGunSkill::vf8 (0x1768B8), r3 = gun, [gun+0x1C] = its hero */
static int on_gun_tick(ppu_context* x)
{
    if (!g_m2_on || t_in_gun || !g_puppet_ref) return 0;
    const uint32_t gun = (uint32_t)x->gpr[3];
    const uint32_t own = ok(gun, 0x20) ? rd32(gun + 0x1C) : 0;
    const int p = player_of(own);
    if (!p) return 0;
    if (p == 2 && g_hero && ok(own, 0x1F08)) vm_base[own + 0x1F07] = vm_base[g_hero + 0x1F07];   /* IS_POWER_MENU_ENABLED as P1's */
    const uint64_t lr = x->lr;
    lo_use(p);
    uint32_t pg[4]; ping_snap(pg);
    t_gun_owner = own; t_in_gun = 1;
    const int ran = coop_call_addr(x, 0x001768B8u);
    t_in_gun = 0; t_gun_owner = 0;
    ping_claim(pg, p);
    if (g_p2pow) p2pow_fired(gun, p);
    lo_rest();
    if (g_test_save == 1 && p == 2 && g_lo_in == 2) {   /* P2_POWERS.md test: an autosave asked while S rests on P2's */
        g_test_save = 2;
        const uint32_t may = v2_call(x, 0x00125804u, SAVE_S, 0, 0);
        v2_call(x, 0x00127EDCu, SAVE_S, 1, 0);
        g_test_hold = 1; g_test_hold_ms = ms_now_c();
        p2pow_test_serialize(x);
        fprintf(stderr, "[coop] p2powers test: autosave asked (func_00127EDC(S, 1), may save now %u) while P2's power menu holds S; S stays P2's until it is serialized (30 s at most)\n", may & 0xFF);
    }
    if (g_test_hold && ms_now_c() - g_test_hold_ms > 30000u) { g_test_hold = 0; fprintf(stderr, "[coop] p2powers test: no save serialized in 30 s: S back to its holder\n"); lo_rest(); }
    if (!ran) { fprintf(stderr, "[coop] menu2: 0x001768B8 is not in coop_call_addr: menu2 off\n"); g_m2_on = 0; return 0; }
    x->lr = lr;
    return 1;
}

/* P2_POWERS.md: the save's serializer (func_0012591C, r3 = S+0x20, r4 = the writer; run by the save update
 * 0x12B9F4 on the game thread before the save thread starts) always reads P1's loadout and flags */
static uint32_t g_save_n;
static uint32_t p1_state_sum(void)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < PFLAGS_N * 4; i++) h = (h ^ vm_base[SAVE_S + PFLAGS_OFF + i]) * 16777619u;
    for (uint32_t i = 0; i < LOADOUT_N * 4; i++) h = (h ^ vm_base[SAVE_S + LOADOUT_OFF + i]) * 16777619u;
    return h;
}
/* P2_POWERS.md 6: PS3RECOMP_COOP_P2POW_TRACE=1, what the power menu's script asks S (who asks, powerk, answer)
 * while a power menu is open; one line per distinct (owner, caller, args, answer) */
static int g_pt_on; static __thread int t_in_pt; static uint32_t g_pt_n;
static uint32_t g_pt_seen[512]; static int g_pt_nseen;
static int pt_once(uint32_t k) { for (int i = 0; i < g_pt_nseen; i++) if (g_pt_seen[i] == k) return 0; if (g_pt_nseen < 512) g_pt_seen[g_pt_nseen++] = k; return 1; }
static int pt_run(ppu_context* x, uint32_t addr, const char* what)
{
    const int own = m2_power_owner();
    if (t_in_pt || !own || (uint32_t)x->gpr[3] != SAVE_S) return 0;
    const uint32_t a4 = (uint32_t)x->gpr[4], a5 = (uint32_t)x->gpr[5], lr = (uint32_t)x->lr;
    char lo[160]; lo_dump(lo, sizeof lo, vm_base + SAVE_S + LOADOUT_OFF);
    t_in_pt = 1; const int ran = coop_call_addr(x, addr); t_in_pt = 0;
    if (!ran) return 0;
    x->lr = lr;
    const uint32_t r = (uint32_t)x->gpr[3];
    const uint32_t k = (uint32_t)own * 0x9E3779B1u ^ addr * 0x85EBCA6Bu ^ lr * 0xC2B2AE35u ^ a4 * 0x27D4EB2Fu ^ (r + 1) * 0x165667B1u ^ (addr >= 0x128000u ? a5 * 0x9E37u : 0);
    if (pt_once(k) && g_pt_n++ < 600)
        fprintf(stderr, "[coop] p2pow trace: P%d menu, S in P%d | %s(S, %d, %d) lr=0x%08X -> 0x%X | p4 %s | loadout %s\n",
                own, g_lo_in, what, (int)a4, (int)a5, lr, r, (int)a4 >= 0 && (int)a4 < 96 ? powerk_name((int)a4) : "-", lo);
    return 1;
}
static int on_pt_flags(ppu_context* x) { return pt_run(x, 0x00124B38u, "flags"); }
/* func_00125074(S, p): the power's karma side against the karma now (S+0x20). The power menu's script asks it
 * through native 0x4B7CA8 (func_0004B508, lr 0x4B524) for every owned power and leaves out the ones it denies
 * (P2_POWERS.md 6, traced): with P1's hero karma, P2's fire powers. While S holds P2's, P2's side answers 1 and
 * the other side 0, without touching S+0x20 (the karma now drives the hero's look and the story's scripts:
 * setting it was tried, 5). */
static uint32_t g_side_n[2];
static int on_pow_side(ppu_context* x)
{
    if (g_p2pow && g_lo_in == 2 && !t_in_pt && (uint32_t)x->gpr[3] == SAVE_S) {
        const int p = (int)(int32_t)x->gpr[4];
        const int sd = p >= 0 && p < (int)PFLAGS_N ? p2pow_side(p) : 0;
        if (sd) {
            x->gpr[3] = sd > 0 ? 1u : 0u;
            if (g_side_n[sd > 0]++ < 4) fprintf(stderr, "[coop] p2powers: karma side of %s asked with S on P2's (lr 0x%08X): %s\n", powerk_name(p), (uint32_t)x->lr, sd > 0 ? "P2's side, yes" : "the other side, no");
            if (g_pt_on && m2_power_owner()) { const uint32_t k = 0x5EEDu ^ (uint32_t)p * 0x27D4EB2Fu ^ (uint32_t)x->lr * 0xC2B2AE35u; if (pt_once(k) && g_pt_n++ < 600)
                fprintf(stderr, "[coop] p2pow trace: P%d menu, S in P2 | side(S, %d) lr=0x%08X -> %d (P2's side override) | p4 %s\n", m2_power_owner(), p, (uint32_t)x->lr, sd > 0, powerk_name(p)); }
            return 1;
        }
    }
    return g_pt_on ? pt_run(x, 0x00125074u, "side") : 0;
}
static int on_pt_slot1(ppu_context* x) { return pt_run(x, 0x00128C74u, "slot128C74"); }
/* func_00055EF8(?, slot) = native 0x4BE378: slot's recent-power list handed to script (observer) */
static int on_pt_slotlist(ppu_context* x)
{
    const int own = m2_power_owner(); const int32_t i = (int32_t)x->gpr[4];
    if (!own || i < 0 || i >= (int32_t)LOADOUT_N) return 0;
    int32_t l[SLIST_MAX + 1]; char b[64] = "?";
    uint32_t h = (uint32_t)own * 0x9E3779B1u ^ (uint32_t)i * 0x85EBCA6Bu ^ (uint32_t)x->lr * 0xC2B2AE35u;
    if (sl_get((uint32_t)i, l)) { sl_dump(b, sizeof b, l); for (int k = 0; k <= l[0]; k++) h = (h ^ (uint32_t)l[k]) * 16777619u; }
    if (pt_once(h) && g_pt_n++ < 600)
        fprintf(stderr, "[coop] p2pow trace: P%d menu, S in P%d | slot list %d -> %s lr=0x%08X | loadout slot %d\n", own, g_lo_in, i, b, (uint32_t)x->lr, (int32_t)rd32(SAVE_S + LOADOUT_OFF + 4u * (uint32_t)i));
    return 0;
}
static __thread int t_in_ser;     /* the body run below enters this hook again: that entry lets it run */
static int on_save_serialize(ppu_context* x)
{
    if (t_in_ser || (uint32_t)x->gpr[3] != SAVE_S + 0x20u) return 0;
    const int was = g_lo_in;
    if (was == 2) lo_use(1);
    const uint32_t sum = p1_state_sum();
    const uint64_t lr = x->lr;
    t_in_ser = 1;
    const int ran = was == 2 ? coop_call_addr(x, 0x0012591Cu) : 0;
    t_in_ser = 0;
    if (was == 2) { x->lr = lr; if (g_test_hold) { g_test_hold = 0; fprintf(stderr, "[coop] p2powers test: the asked save serialized %u ms after the ask, with S on P2's\n", ms_now_c() - g_test_hold_ms); } lo_rest(); }
    if (g_save_n++ < 32)
        fprintf(stderr, "[coop] p2powers: save serialized from P1's loadout and flags (sum 0x%08X)%s\n", sum,
                was == 2 ? (ran ? " | S held P2's: swapped out for it" : " | S held P2's but 0x0012591C is not in coop_call_addr: swapped out, left as P1's") : "");
    return ran;
}

static void m2_close(int i, const char* why)
{
    m2_entry* e = &g_m2[i];
    const uint32_t m = e->menu; const int p = e->owner;
    if (e->pause_cleared && is_cmenu(m)) vm_base[m + 0x350] = e->pause_saved;
    /* the joyids back as the game had them, so a later open by the game's own path reads its pad;
     * a CMenu still active keeps its pad (its focus was registered there) */
    for (int k = 0; k < e->njoy; k++) {
        const uint32_t jm = e->joy_menu[k];
        if (is_cmenu(jm) && !cmenu_up(jm)) wr32(jm + 0x348, (uint32_t)e->joy_was[k]);   /* a slot it left behind: focus_sweep frees it by pad */
        else fprintf(stderr, "[coop] menu2: CMenu 0x%08X still active at close: joyid left at %d\n", jm, ok(jm, 0x350) ? (int)rd32(jm + 0x348) : -9);
    }
    const int power = e->power, rec = e->rec, joined = e->joined;
    const uint32_t open_ms = e->open_ms, clamped = e->clamped, refused = e->refused, h0 = e->hidden[0], h1 = e->hidden[1];
    memset(e, 0, sizeof *e);
    if (!t_in_gun) lo_rest();                         /* inside a gun call its wrap puts S back after the body */
    char b[160] = ""; if (power && g_lo_p2_have) lo_dump(b, sizeof b, g_lo_in == 2 ? vm_base + SAVE_S + LOADOUT_OFF : g_lo_p2);
    fprintf(stderr, "[coop] menu2: menu %d 0x%08X of P%d closed (%s) after %u ms | clock writes replaced: %u | draws skipped on P1's view %u, P2's %u | refused %u%s%s%s\n",
            rec, m, p, why, ms_now_c() - open_ms, clamped, h0, h1, refused, joined ? " | both had asked for the pause" : "",
            power ? " | P2 loadout: " : "", b);
}
static void m2_reset_all(void)
{
    act_reset();
    for (int i = 0; i < M2_MAX; i++) {
        if (g_m2[i].pause_cleared && is_cmenu(g_m2[i].menu)) vm_base[g_m2[i].menu + 0x350] = g_m2[i].pause_saved;
        memset(&g_m2[i], 0, sizeof g_m2[i]);
    }
    g_lo_in = 1;                                      /* clone_forget put P1's back first */
    /* g_m2_frozen stays: the next menu2_tick sees no menu and lets the clock and the sound go */
}

/* a lifted call with r3/r4/f1 on the thread's context, put back after */
static void m2_call(ppu_context* c, uint32_t addr, uint32_t a, uint32_t b, double f)
{
    ppu_context s = *c;
    c->gpr[2] = GAME_TOC; c->gpr[3] = a; c->gpr[4] = b; c->fpr[1] = f;
    t_clock_own = 1;
    if (!coop_call_addr(c, addr)) fprintf(stderr, "[coop] menu2: 0x%08X is not in coop_call_addr\n", addr);
    t_clock_own = 0;
    *c = s;
}
/* M3: the world stops only when both players are in a menu that would have paused it (or one asked
 * for the other's open pause menu) */
static void m2_pause_eval(ppu_context* c)
{
    int has[3] = { 0, 0, 0 }, joined = 0;
    for (int i = 0; i < M2_MAX; i++) {
        const m2_entry* e = &g_m2[i];
        if (!e->menu || !e->owner || !m2_open(e)) continue;
        if (e->pausey) has[e->owner] = 1;
        if (e->joined) joined = 1;
    }
    const int want = joined || (has[1] && has[2]);
    if (want == g_m2_frozen) return;
    g_m2_frozen = want;
    m2_call(c, 0x00084A90u, CLOCK, 3, want ? 0.0 : (double)g_clk_other[3]);
    m2_call(c, want ? 0x00316C78u : 0x00316A9Cu, SOUND_MGR, 7, 0.0);
    fprintf(stderr, "[coop] menu2: %s | clock slot 3 %.3f, scale %.3f\n",
            want ? (joined ? "both players asked for the pause: world and sound paused" : "both players are in a pausing menu: world and sound paused")
                 : "a player left the menus: world and sound run again", rdf(CLOCK + 0x34 + 4 * 3), rdf(CLOCK + 0x10));
}

/* the player who asked for a menu: from the gun wrap, CHero::vf83 (r31 = the hero at 0x14DA38),
 * vt_008DED60::vf1 (its pad, seen by on_pad_start), or a script of an owned menu */
static __thread uint32_t t_pad_open;
static __thread int t_force_opener;   /* a menu menu2 opens itself for a player (P2's SELECT map) */
static int on_pad_start(ppu_context* x) { const uint32_t o = (uint32_t)x->gpr[3]; t_pad_open = ok(o, 8) ? rd32(o + 4) : 0; return 0; }
static int m2_opener(ppu_context* x)
{
    if (t_force_opener) return t_force_opener;
    if (t_gun_owner) return player_of(t_gun_owner);
    const uint32_t lr = (uint32_t)x->lr;
    if (lr == 0x0014DA3Cu) return player_of((uint32_t)x->gpr[31]);
    if (lr == 0x00189FACu) { const uint32_t p = t_pad_open; t_pad_open = 0; return pad_player(p); }
    if (g_pause2_on) { const int j = m2_entry_of(script_self()); if (j >= 0) return g_m2[j].owner; }
    return 0;
}

/* M1 + M3: func_001BADB8(record r3, joyid r4) finds the CMenu of the record and activates it */
static __thread int t_in_open;
static int on_menu_open(ppu_context* x)
{
    if (!g_m2_on || t_in_open || !g_puppet_ref) return 0;
    const int id = (int)(int32_t)x->gpr[3];
    const int power = id == 690 || id == 691;
    if (!power && !g_pause2_on) return 0;
    const int p = m2_opener(x);
    if (!p) return 0;                                 /* nobody's: as the game does it */
    for (int j = 0; j < M2_MAX; j++) if (g_m2[j].menu && !m2_open(&g_m2[j])) m2_close(j, "closed before a new open");
    const uint64_t lr = x->lr;
    /* the menu the body will activate: func_001B873C(record), the find it starts with */
    ppu_context s0 = *x;
    x->gpr[2] = GAME_TOC; x->gpr[3] = (uint32_t)id;
    const uint32_t m = coop_call_addr(x, 0x001B873Cu) ? (uint32_t)x->gpr[3] : 0;
    *x = s0;
    if (!is_cmenu(m) || (power && !is_power_menu(m))) return 0;   /* none of that record: the game's own path */
    int i = m2_find(m);
    if (i >= 0 && g_m2[i].owner && g_m2[i].owner != p) {
        m2_entry* o = &g_m2[i];
        if (!o->power && o->pausey && !o->joined) {
            o->joined = p;
            fprintf(stderr, "[coop] menu2: P%d asked for menu %d that P%d has open: both want the pause, the world stops until it closes\n", p, id, o->owner);
        } else if (o->refused++ < 8) fprintf(stderr, "[coop] menu2: P%d asked for menu %d while P%d has it open: refused\n", p, id, o->owner);
        x->gpr[3] = 0;
        return 1;
    }
    if (power) {
        const int other = m2_power_owner();
        if (other && other != p) {
            for (int j = 0; j < M2_MAX; j++) if (g_m2[j].power && g_m2[j].owner == other) { if (g_m2[j].refused++ < 8) fprintf(stderr, "[coop] menu2: P%d asked for menu %d while P%d has a power menu open: refused\n", p, id, other); break; }
            x->gpr[3] = 0;
            return 1;
        }
    }
    const int fresh = i < 0;
    if (fresh && (i = m2_new(m, p, id)) < 0) return 0;
    m2_entry* e = &g_m2[i];
    e->power = power;
    m2_unpause(e);                                    /* M3 */
    e->owner = p;                                     /* before the body: its clock writes, joyid and draws are this menu's */
    const uint32_t b0 = rd32(PAD0 + 0x1C), b1 = rd32(PAD1 + 0x1C), j0 = rd32(m + 0x348);
    /* the owner's pad before the body, not only at vf77: 690's script checks its button on its own
     * JOYSTICK_THUNK ([m+0x318] through func_001B8698) when triggered, before vf77 registers the focus.
     * With joyid 0 it read P1's pad, saw the button up and UNTRIGGERed at once (vf76 "inside the
     * open"); the activation still ran and the menu, its release watch gone, held pad 1 for good
     * [measured: runs/coopui_025155 P2 LEFT vs runs/coopui_025532 P1 LEFT] */
    if ((int32_t)j0 != p - 1) {
        int k = 0; for (; k < e->njoy; k++) if (e->joy_menu[k] == m) break;
        if (k == e->njoy && k < 6) { e->joy_menu[k] = m; e->joy_was[k] = (int32_t)j0; e->njoy++; }
        wr32(m + 0x348, (uint32_t)(p - 1));
    }
    if (menu_focus_pad(m) < 0) wr32(m + 0x318, PAD0 + (uint32_t)(p - 1) * PAD_STRIDE);   /* the thunk's pad until vf77 sets it */
    t_in_open = 1; const int ran = coop_call_addr(x, 0x001BADB8u); t_in_open = 0;
    if (!ran) { m2_close(i, "not in coop_call_addr"); fprintf(stderr, "[coop] menu2: 0x001BADB8 is not in coop_call_addr: menu2 off\n"); g_m2_on = 0; return 0; }
    x->lr = lr;
    if (fresh)
        fprintf(stderr, "[coop] menu2: P%d opened menu %d 0x%08X (%s, lr 0x%08X) | pad0 +1C 0x%08X pad1 +1C 0x%08X | IS_PAUSE_MENU %u%s USE_PAUSE_BACKGROUND %u | joyid %d -> %d | open %d | clock scale %.3f (slot3 %.3f slot11 %.3f slot14 %.3f)\n",
                p, id, m, t_gun_owner ? "gun" : (uint32_t)lr == 0x0014DA3Cu ? "hero START" : (uint32_t)lr == 0x00189FACu ? "pad START" : "script of an owned menu",
                (uint32_t)lr, b0, b1, e->pause_cleared ? e->pause_saved : vm_base[m + 0x350], e->pause_cleared ? " (cleared)" : "",
                vm_base[m + 0x351], (int)j0, (int)rd32(m + 0x348), menu_is_open(m), rdf(CLOCK + 0x10),
                rdf(CLOCK + 0x34 + 4 * 3), rdf(CLOCK + 0x34 + 4 * 11), rdf(CLOCK + 0x34 + 4 * 14));
    if (!m2_open(e)) m2_close(i, "the activation left it closed");
    return 1;
}

/* M2: CMenu::vf77 (0x1BA9D8) runs on every CMenu activation, before func_001BA658 registers the menu's
 * input focus on pad [+0x348] (func_001B88D8) [code]. The power menus sit at joyid 0 [measured], so
 * they listened to pad 0 whoever opened them. An owned menu and every CMenu under it get the owner's
 * pad here; the deactivation releases the same pad, as the joyid does not change while it is active.
 * A CMenu that is not under an owned menu but is activated by an owned menu's script (PUSH_MENU,
 * SWITCH_TO_MENU, the map or options out of the pause menu), or a sub-menu that would pause, becomes
 * an entry of the same owner. */
/* every CMenu activation (vf77) and deactivation (vf78) while a clone exists, 160 lines: which menu is
 * the visible pause page, who opens and closes it, on which pad */
static uint32_t g_mtrace_n; static uint32_t g_pad_select = 0x2000u;   /* SELECT in the game's pad word +0x1C (PS3RECOMP_COOP_PAD_SELECT) */ static uint32_t g_m2_pad_unsure, g_m2_inherit_said;
static void menu_trace(const char* what, ppu_context* x, uint32_t m)
{
    if (!g_puppet_ref || g_mtrace_n >= 160 || !is_cmenu(m)) return;
    g_mtrace_n++;
    const uint32_t par = ok(m, 0x20) ? rd32(m + 0x1C) : 0, ss = script_self();
    const int e = m2_find(m), u = m2_entry_of(m);
    fprintf(stderr, "[coop] menu trace: %s CMenu %d 0x%08X (parent 0x%08X%s%d) joyid %d +30E %u alpha %.2f +2C4 %u pause %u | lr 0x%08X script 0x%08X (rec %d) | focus pad %d | entry %d under %d%s\n",
            what, menu_record(m), m, par, is_cmenu(par) ? " CMenu " : " rec ", is_cmenu(par) ? menu_record(par) : -1, (int)rd32(m + 0x348), vm_base[m + 0x30E],
            rdf(m + 0x2D8), rd32(m + 0x2C4), vm_base[m + 0x350], (uint32_t)x->lr, ss, is_cmenu(ss) ? menu_record(ss) : -1,
            menu_focus_pad(m), e, u, t_in_open ? " (inside an owned open)" : "");
}
static int on_cmenu_deact78(ppu_context* x) { if (g_m2_on) { menu_trace("-", x, (uint32_t)x->gpr[3]); act_del((uint32_t)x->gpr[3]); } return 0; }
static int on_cmenu_activate(ppu_context* x)
{
    if (!g_m2_on) return 0;
    const uint32_t m = (uint32_t)x->gpr[3];
    if (!is_cmenu(m)) return 0;
    menu_trace("+", x, m);
    act_add(m);
    int i = m2_find(m);
    if (i < 0) {
        int j = m2_entry_of(m), owner = 0;
        if (j >= 0) { if (vm_base[m + 0x350]) owner = g_m2[j].owner; }
        else if (g_pause2_on && (j = m2_entry_of(script_self())) >= 0) owner = g_m2[j].owner;
        /* a pausing CMenu opened outside menu2 (P1's SELECT map 703: vf75 from no script, the global pause
         * [measured: runs/coopui_025532]): the player whose pad has a button down owns it */
        int pad_owner = 0;
        if (!owner && j < 0 && g_pause2_on && g_puppet_ref && vm_base[m + 0x350]) {
            /* SELECT itself, not "any button": with P2 holding anything when P1 opened the map, the map was
             * left to the game, a global pause [AUTOPLAY_FINDINGS.md 6: 3 of 20] */
            const uint32_t b0 = rd32(PAD0 + 0x1C), b1 = rd32(PAD1 + 0x1C);
            const uint32_t s0 = b0 & g_pad_select, s1 = b1 & g_pad_select;
            pad_owner = s0 && !s1 ? 1 : s1 && !s0 ? 2 : t_force_opener ? t_force_opener : 0;
            /* opened from inside an owned menu (the powers/XP page 691 out of the pause menu: both pads
             * already let go, so no SELECT and no button) -> the owner of the newest owned menu entry. The entry
             * is still there: 688 switches to 691 (688's vf76 first), and menu2_tick drops 688's entry only on
             * the next frame [AUTOPLAY_FINDINGS.md 7: "owner unclear", P2 left on the null pad / world paused;
             * measured: runs/coopui_powerspage_081553_1643524] */
            if (!pad_owner) {
                uint32_t best_ms = 0;
                for (int k = 0; k < M2_MAX; k++)
                    if (g_m2[k].menu && g_m2[k].owner && g_m2[k].menu != m && (!pad_owner || g_m2[k].open_ms - best_ms < 0x80000000u)) {
                        pad_owner = g_m2[k].owner; best_ms = g_m2[k].open_ms;
                    }
                if (pad_owner && g_m2_inherit_said++ < 8)
                    fprintf(stderr, "[coop] menu2: pausing CMenu %d 0x%08X opened while P%d's menu is up: P%d's\n", menu_record(m), m, pad_owner, pad_owner);
            }
            if (!pad_owner && g_m2_pad_unsure++ < 8)
                fprintf(stderr, "[coop] menu2: pausing CMenu %d 0x%08X opened outside menu2, pads +1C 0x%08X / 0x%08X: owner unclear, left to the game\n", menu_record(m), m, b0, b1);
        }
        if (pad_owner) {
            if ((i = m2_new(m, pad_owner, menu_record(m))) < 0) return 0;
            g_m2[i].adopted = 1;
            m2_unpause(&g_m2[i]);
            fprintf(stderr, "[coop] menu2: pausing CMenu %d 0x%08X opened outside menu2 by P%d (pads +1C 0x%08X / 0x%08X): P%d's (IS_PAUSE_MENU %u, cleared)\n",
                    g_m2[i].rec, m, pad_owner, rd32(PAD0 + 0x1C), rd32(PAD1 + 0x1C), pad_owner, g_m2[i].pause_saved);
        } else if (owner) {
            const int from = g_m2[j].rec;
            if ((i = m2_new(m, owner, menu_record(m))) < 0) return 0;
            g_m2[i].adopted = 1;
            m2_unpause(&g_m2[i]);
            fprintf(stderr, "[coop] menu2: CMenu %d 0x%08X opened from menu %d of P%d: P%d's too (IS_PAUSE_MENU %u%s)\n",
                    g_m2[i].rec, m, from, owner, owner, g_m2[i].pause_cleared ? g_m2[i].pause_saved : vm_base[m + 0x350], g_m2[i].pause_cleared ? ", cleared" : "");
        } else if (j < 0) return 0;
        else i = j;                                   /* a plain sub-menu: the pad of the menu it hangs under */
    }
    m2_entry* e = &g_m2[i];
    if (m != e->menu) { int k = 0; for (; k < e->nkids; k++) if (e->kids[k] == m) break; if (k == e->nkids && k < 8) e->kids[e->nkids++] = m; }
    const int32_t want = e->owner - 1, was = (int32_t)rd32(m + 0x348);
    if (was == want) return 0;
    if (was < 0 && m != e->menu) return 0;            /* -1 under a menu: it follows its parent's focus (func_001B8698) */
    wr32(m + 0x348, (uint32_t)want);
    { int k = 0; for (; k < e->njoy; k++) if (e->joy_menu[k] == m) break;
      if (k == e->njoy && k < 6) { e->joy_menu[k] = m; e->joy_was[k] = was; e->njoy++; } }
    fprintf(stderr, "[coop] menu2: CMenu 0x%08X (record %d) of menu %d -> joyid %d (was %d)\n", m, menu_record(m), e->rec, want, was);
    return 0;
}

/* CMenu::vf76 (deactivate) of an owned menu, observed: who closed it (lr, the script running) and the
 * pad state then. P2's 688 opened and was closed inside the same open call ("the activation left it
 * closed", /tmp/coop_host_live.log 12/11); this line names the closer. */
static uint32_t g_m2_deact_said;
static int on_cmenu_deactivate(ppu_context* x)
{
    if (!g_m2_on) return 0;
    const uint32_t m = (uint32_t)x->gpr[3];
    menu_trace("x (vf76, untrigger)", x, m);
    const int i = m2_find(m);
    if (i < 0 || g_m2_deact_said++ >= 24) return 0;
    fprintf(stderr, "[coop] menu2: menu %d 0x%08X of P%d deactivated (lr 0x%08X, script self 0x%08X%s, %u ms after open) | joyid %d, focus pad %d, +2C4 %u, IS_PAUSE_MENU %u | pad1 +1C 0x%08X\n",
            g_m2[i].rec, m, g_m2[i].owner, (uint32_t)x->lr, script_self(), t_in_open ? ", inside the open" : "",
            ms_now_c() - g_m2[i].open_ms, (int)rd32(m + 0x348), menu_focus_pad(m), rd32(m + 0x2C4), vm_base[m + 0x350], rd32(PAD1 + 0x1C));
    return 0;
}

/* M3: func_00084A90(clock, slot, f1): one factor of the world clock (game dt = real dt x the product of
 * slots 0..18). A write by an owned menu's script (native 0x948 at lr 0x4D1C0, every frame while the
 * power menus are open [measured]) or by the gun of a player in their power menu (slot 14 ramp) gets
 * the factor the rest of the game last asked for that slot; every other write passes and is kept as
 * that factor (BUG_HUNT.md H6). A few compares per call; 4 log lines per menu. */
static int on_clock_slot(ppu_context* x)
{
    if (!g_m2_on || t_clock_own || (uint32_t)x->gpr[3] != CLOCK) return 0;
    const uint32_t slot = (uint32_t)x->gpr[4];
    if (slot > 18) return 0;
    int i = -1;
    if ((g_m2_slot_mask >> slot & 1u) && m2_any_open()) {
        if ((uint32_t)x->lr == 0x0004D1C0u) i = m2_entry_of(script_self());
        else if (t_in_gun) { const int p = player_of(t_gun_owner); for (int k = 0; k < M2_MAX; k++) if (g_m2[k].menu && g_m2[k].power && g_m2[k].owner == p) { i = k; break; } }
    }
    if (i < 0) { g_clk_other[slot] = (float)x->fpr[1]; return 0; }
    m2_entry* e = &g_m2[i];
    const double use = g_m2_frozen && slot == 3 ? 0.0 : (double)g_clk_other[slot];
    if (x->fpr[1] == use) return 0;
    g_clk_reapply |= 1u << slot;
    if (e->clamped++ < 4)
        fprintf(stderr, "[coop] menu2: clock slot %u %.3f -> %.3f (menu %d of P%d asked; the rest of the game's value) lr=0x%08X\n", slot, x->fpr[1], use, e->rec, e->owner, (uint32_t)x->lr);
    x->fpr[1] = use;
    return 0;                                         /* the body runs with the replaced factor */
}

/* M2 (radial): CRadialMenu::vf75 (activate) registers the focus of pad [+0x49C] */
static int on_radial_open(ppu_context* x)
{
    if (!g_m2_on) return 0;
    const uint32_t r = (uint32_t)x->gpr[3];
    if (!ok(r, 0x4D0) || rd32(r) != VT_CRADIAL) return 0;
    const int i = m2_entry_of(r);
    if (i < 0) return 0;
    const uint32_t pad = (uint32_t)(g_m2[i].owner - 1);
    if (rd32(r + 0x49C) != pad) { wr32(r + 0x49C, pad); fprintf(stderr, "[coop] menu2: radial 0x%08X of menu %d -> pad %u\n", r, g_m2[i].rec, pad); }
    return 0;
}

/* a deactivated CMenu (+0x30E 0) still in slot 4 of a pad: nothing will ever release it (its deactivation
 * already ran, on another pad), and the hero of that pad reads the null pad. Two frames in a row, then the
 * slot is cleared through func_0018A1C0(pad, 4, 0), which recomputes the focus: the hero gets its pad
 * back. Activation and deactivation set +0x30E and run vf77/vf78 in the same call [code: CUno::vf75,
 * vf76, func_00427A7C, func_00427CCC], so a closed menu in the slot is never a menu half way through.
 * The one other taker, CMenu::vf17, registers a closed menu only with +0x2C4 > 0; a closed menu in slot 4
 * would take the pad from that pad's hero, which never happens in play (P1 moves), so it is stale too. */
static uint32_t g_fs_menu[2], g_fs_n[2], g_fs_cleared;
/* a CMenu past its vf78 still in slot 4 of a pad: its release did not free the slot (688 with
 * IS_PAUSE_MENU cleared, for P1 and P2 alike [measured: runs/coopui_000020, pad 1 held after P2's
 * CIRCLE closed the page, pad 0 held 52 s after P1's]) and that pad's hero reads the null pad. Two frames,
 * then func_0018A1C0(pad, 4, 0) frees it and recomputes the focus. A menu still between vf77 and vf78
 * (the page's input root) is left alone. */
static void focus_sweep(ppu_context* c)
{
    if (!g_puppet_ref) return;                        /* co-op only: the single-player game is left as it is */
    for (int p = 0; p < 2; p++) {
        const uint32_t s = pad_slot(p, 4), m = s ? s - 0x314u : 0;
        if (!s || !is_cmenu(m) || cmenu_up(m)) { g_fs_menu[p] = 0; g_fs_n[p] = 0; continue; }
        if (m != g_fs_menu[p]) { g_fs_menu[p] = m; g_fs_n[p] = 1; continue; }
        if (++g_fs_n[p] < 2) continue;
        const uint32_t pad = PAD0 + (uint32_t)p * PAD_STRIDE;
        ppu_context sv = *c;
        c->gpr[2] = GAME_TOC; c->gpr[3] = pad; c->gpr[4] = 4; c->gpr[5] = 0;
        const int ran = coop_call_addr(c, 0x0018A1C0u);
        *c = sv;
        g_fs_menu[p] = 0; g_fs_n[p] = 0;
        const uint32_t h = p ? g_puppet_ref : g_hero;
        if (g_fs_cleared++ < 16)
            fprintf(stderr, "[coop] focus: pad %d held by deactivated CMenu %d 0x%08X (joyid %d): slot 4 %s | P%d +2B4 now 0x%08X\n",
                    p, menu_record(m), m, (int)rd32(m + 0x348), ran ? "cleared" : "NOT cleared (0x0018A1C0 not in coop_call_addr)",
                    p + 1, h && ok(h, 0x2B8) ? rd32(h + 0x2B4) : 0);
    }
}

/* AUTOPLAY_FINDINGS.md 5: P2's SELECT never opened the map (0 of 19): the map is opened from pad 0 only.
 * SELECT let go on pad 1, with nothing of P2's open, opens record 703 for P2 the way the gun opens the
 * power menus (func_001BADB8(703, -1) through on_menu_open, P2 the opener). */
static uint32_t g_p2_sel_prev, g_p2_maps;
static void p2_select_tick(ppu_context* c)
{
    if (!g_pause2_on || !g_puppet_ref || g_m2_frozen) return;
    /* on the release: opened on the press, the map's own script saw SELECT still pressed on its pad and
     * closed it 11 ms later [measured: runs/coopui_map_*, vf76 from lr 0x1BB448 with pad1 +1C 0x2000] */
    const uint32_t b = rd32(PAD1 + 0x1C) & g_pad_select, edge = g_p2_sel_prev & ~b;
    g_p2_sel_prev = b;
    if (!edge || rd32(g_puppet_ref + 0x2B4) != PAD1) return;   /* P2's hero reads pad 1: no menu has it */
    for (int i = 0; i < M2_MAX; i++) if (g_m2[i].menu && g_m2[i].owner == 2) return;
    ppu_context sv = *c;
    c->gpr[2] = GAME_TOC; c->gpr[3] = 703; c->gpr[4] = (uint64_t)(int64_t)-1;
    t_force_opener = 2;
    const int ran = coop_call_addr(c, 0x001BADB8u);
    t_force_opener = 0;
    *c = sv;
    if (g_p2_maps++ < 8) fprintf(stderr, "[coop] menu2: P2's SELECT: map 703 opened for P2%s\n", ran ? "" : " (NOT: 0x001BADB8 not callable)");
}

/* once a frame: the open menus still open (closing is the game's: the owner's pad, the script); the
 * world pause when both are in; the clock slots back to the game's own values after the last menu */
static void menu2_tick(ppu_context* c)
{
    for (int i = 0; i < M2_MAX; i++) {
        const uint32_t m = g_m2[i].menu;
        if (!m) continue;
        if (!is_cmenu(m)) m2_close(i, "menu object gone");
        else if (!m2_open(&g_m2[i])) m2_close(i, "game closed it");
    }
    if (!c || coop_tid() != g_game_tid) return;
    focus_sweep(c);
    p2_select_tick(c);
    m2_pause_eval(c);
    if (g_clk_reapply && !m2_any_open()) {
        for (uint32_t s = 0; s < 19; s++)
            if ((g_clk_reapply >> s & 1u) && rdf(CLOCK + 0x34 + 4 * s) != g_clk_other[s]) {
                fprintf(stderr, "[coop] menu2: clock slot %u back to the game's %.3f (was %.3f)\n", s, g_clk_other[s], rdf(CLOCK + 0x34 + 4 * s));
                m2_call(c, 0x00084A90u, CLOCK, s, (double)g_clk_other[s]);
            }
        g_clk_reapply = 0;
    }
}

/* ---- the HUD per player (docs/coop/SPLIT_UI.md), PS3RECOMP_COOP_HUD2 ----
 * The clone came out of hero 1's own CHeroSite, so its container C2 brought a copy of everything hero 1's
 * container C1 holds: 79 CUno (the HUD: meters, prompts, map, counters), 23 CTextBox, 23 CFill, a
 * CRadio, cameras [measured: the site spawn's class count, play-20261112-195919.log]. Both HUDs were drawn
 * in every frame, one over the other, so both halves showed the same (P1's, drawn last) HUD and every
 * prompt or popup twice. C2's scripts ask "the hero" and get P2 (on_get_hero), so its widgets follow P2.
 * The draw (CUno::vf43, per widget and view) is the gate: a widget of C2 is drawn only in P2's view;
 * a widget of C1 is kept out of P2's view once a C2 widget of the same class has been drawn (so a HUD
 * piece C2 lacks still shows in both). Level and story widgets (neither container) stay in both, and
 * menus are left to the menu2 entries. With one view (no split, no stream) C2's copy is not drawn.
 * The meters: a C2 meter whose hero (+0x320) is hero 1 or none gets the clone. A C1 meter with no C2
 * copy shows P2 on P2's frames instead: its hero swapped for the update (vf80) and the CAnimationMeter
 * state (+0x1A0..+0x1CF: smoothing, range, current, goal) kept per player and swapped at each frame. */
#define VT_DMGMETER   0x8EFFF8u
#define VT_MAGMETER   0x8EFC98u
#define VT_COMBOMETER 0x8EFAE8u
#define VT_ANIMMETER  0x8F04F0u
#define HUDW_N 2048
static uint32_t g_hw_obj[HUDW_N], g_hw_vt[HUDW_N]; static uint8_t g_hw_w[HUDW_N];
static uint32_t g_hw_c1, g_hw_c2;
/* 0 level, 1 C1 (hero 1), 2 C2 (the clone); | 4 when it is or hangs under a CMenu */
static int hud_world(uint32_t o)
{
    const uint32_t hx = g_hero && ok(g_hero, 0x20) ? rd32(g_hero + 0x18) : 0;
    const uint32_t c1 = ok(hx, 0x20) ? rd32(hx + 0x1C) : 0;
    if (c1 != g_hw_c1 || g_site_c2 != g_hw_c2) { memset(g_hw_obj, 0, sizeof g_hw_obj); g_hw_c1 = c1; g_hw_c2 = g_site_c2; }
    const uint32_t h = (o * 2654435761u) >> 21;
    if (g_hw_obj[h] == o && g_hw_vt[h] == rd32(o)) return g_hw_w[h];
    int w = 0, menu = 0; uint32_t p = o;
    for (int i = 0; i < 12 && ok(p, 0x60); i++) {
        if (rd32(p) == VT_CMENU) menu = 1;
        if (!w) {
            const uint32_t xx = rd32(p + 0x18);
            if (ok(xx, 0x20)) { const uint32_t cc = rd32(xx + 0x1C); if (g_site_c2 && cc == g_site_c2) w = 2; else if (c1 && cc == c1) w = 1; }
        }
        p = rd32(p + 0x1C);
    }
    g_hw_obj[h] = o; g_hw_vt[h] = rd32(o); g_hw_w[h] = (uint8_t)(w | menu << 2);
    return w | menu << 2;
}
#define SEEN2_MAX 48
static uint32_t g_seen2[SEEN2_MAX]; static int g_nseen2;
static uint32_t g_hud_hidden[2], g_hud_ms;
static int seen2(uint32_t vt) { for (int i = 0; i < g_nseen2; i++) if (g_seen2[i] == vt) return 1; return 0; }
static void seen2_add(uint32_t vt, uint32_t o)
{
    if (seen2(vt) || g_nseen2 >= SEEN2_MAX) return;
    g_seen2[g_nseen2++] = vt;
    if (g_nseen2 <= 24) fprintf(stderr, "[coop] hud2: P2's HUD draws a vt 0x%08X widget (0x%08X): hero 1's copies of it now only in P1's view\n", vt, o);
}

typedef struct { uint32_t meter, anim, vt; uint8_t st[2][0x30]; uint8_t have[2]; } hud_meter;
#define HM_MAX 8
static hud_meter g_hm[HM_MAX]; static int g_nhm;
static uint32_t g_meter_fixed, g_meter_swaps;
static __thread int t_in_meter;
static void hud_track(uint32_t m)
{
    for (int i = 0; i < g_nhm; i++) if (g_hm[i].meter == m) return;
    const uint32_t a = rd32(m + 0x31C);
    if (g_nhm >= HM_MAX || !ok(a, 0x1D0) || rd32(a) != VT_ANIMMETER) return;
    memset(&g_hm[g_nhm], 0, sizeof g_hm[g_nhm]);
    g_hm[g_nhm].meter = m; g_hm[g_nhm].anim = a; g_hm[g_nhm].vt = rd32(m);
    g_nhm++;
    fprintf(stderr, "[coop] hud2: meter 0x%08X (vt 0x%08X) has no P2 copy drawn: it shows P2 on P2's frames (bar 0x%08X)\n", m, rd32(m), a);
}
/* after a frame: the tracked meters get the state of the player whose frame comes next */
static void hud_flip(int next)
{
    if (next == g_hud_next) return;
    const int cur = g_hud_next;
    for (int i = 0; i < g_nhm; i++) {
        hud_meter* t = &g_hm[i];
        const int alive = ok(t->meter, 0x330) && rd32(t->meter) == t->vt && rd32(t->meter + 0x31C) == t->anim && ok(t->anim, 0x1D0) && rd32(t->anim) == VT_ANIMMETER;
        if (alive) {
            uint8_t* s = vm_base + t->anim + 0x1A0;
            memcpy(t->st[cur], s, 0x30); t->have[cur] = 1;
            if (t->have[next]) memcpy(s, t->st[next], 0x30);
        }
        if (!alive || (next == 0 && seen2(t->vt))) { g_hm[i] = g_hm[--g_nhm]; i--; }   /* P1's state is in: dropped */
    }
    g_hud_next = next;
}
static void hud_reset(void)
{
    g_nhm = 0; g_hud_next = 0; g_nseen2 = 0;
    memset(g_hw_obj, 0, sizeof g_hw_obj);
}
/* CDamageMeter (0x42A090, r4 = snap), CMagicMeter::vf80 (0x4299EC): hero at +0x320;
 * CMeleeComboMeter's update (0x429CDC) reads the global hero */
static int on_meter(ppu_context* x, uint32_t addr, int global)
{
    const uint32_t cl = g_puppet_ref, m = (uint32_t)x->gpr[3];
    if (!g_hud2_on || t_in_meter || !cl || !ok(m, 0x330) || coop_tid() != g_game_tid) return 0;
    const int w = hud_world(m) & 3;
    if (w == 0) return 0;
    if (w == 1) {
        if (seen2(rd32(m))) return 0;                 /* P2 has its own: this one is P1's, in P1's view */
        hud_track(m);
        if (g_hud_next != 1) return 0;
    }
    const uint64_t lr = x->lr;
    int ran;
    if (global) {
        t_in_meter = 1; ran = hero_swap_call(x, addr, cl); t_in_meter = 0;
        if (ran <= 0) return 0;
    } else {
        const uint32_t h = rd32(m + 0x320);
        if (h == cl || (h && h != g_hero)) return 0;
        if (w == 2) {
            wr32(m + 0x320, cl);
            if (g_meter_fixed++ < 4) fprintf(stderr, "[coop] hud2: P2's meter 0x%08X (vt 0x%08X) read %s: now reads P2\n", m, rd32(m), h ? "hero 1" : "no hero");
            return 0;                                 /* the body runs on P2 */
        }
        wr32(m + 0x320, cl);
        t_in_meter = 1; ran = coop_call_addr(x, addr); t_in_meter = 0;
        if (rd32(m + 0x320) == cl) wr32(m + 0x320, h);
        if (!ran) return 0;
    }
    x->lr = lr;
    g_meter_swaps++;
    return 1;
}
static int on_meter_damage(ppu_context* x) { return on_meter(x, 0x0042A090u, 0); }
static int on_meter_magic(ppu_context* x)  { return on_meter(x, 0x004299ECu, 0); }
static int on_meter_combo(ppu_context* x)  { return on_meter(x, 0x00429CDCu, 1); }

/* the view a vf43 draws for: 0 P1's, 1 P2's, -1 not known (outside the render driver) */
static int draw_view_k(uint32_t v)
{
    if (v && v == g_v2) return 1;
    if (v && v == g_m2_v1) return 0;
    if (t_in_rdrv) return g_m2_cur_k;                 /* some other view object inside the driver: the frame's */
    return -1;
}

/* M5 + HUD2: CUno::vf43 (0x426A70, reached through the UI draw interface at +0x100, slot 2) draws one
 * widget for the view in r4: it tests visibility (vf79), draws its joints (func_00178F44) and the text
 * boxes on its +0x110 list (func_00380894) [code]. Skipping it draws nothing of that widget. */
static uint32_t g_m2_gate_other;
static int on_uno_draw(ppu_context* x)
{
    const uint32_t o = (uint32_t)x->gpr[3], v = (uint32_t)x->gpr[4];
    const int two_views = g_split_on || g_remote_alt;
    if (g_m2_on && m2_any_open()) {
        const int i = m2_entry_of(o);
        if (i >= 0 && g_m2_hide_on && two_views) {
            m2_entry* e = &g_m2[i];
            const int k = draw_view_k(v);
            if (k < 0) {
                if (g_m2_gate_other++ < 4) fprintf(stderr, "[coop] menu2: widget 0x%08X of menu %d drawn outside the render driver for view 0x%08X (vt 0x%08X): left drawn\n",
                                                    o, e->rec, v, ok(v, 4) ? rd32(v) : 0);
                return 0;
            }
            const int draw = e->owner == k + 1 || e->joined;
            if (e->gate_said++ < 2)
                fprintf(stderr, "[coop] menu2: menu %d widget 0x%08X drawn for view 0x%08X (%s, in driver %d) -> %s\n", e->rec, o, v,
                        v == g_v2 ? "v2" : v == g_m2_v1 ? "v1" : "other", t_in_rdrv, draw ? "drawn" : "skipped");
            if (draw) return 0;
            e->hidden[k]++;
            return 1;                                 /* vf43 returns nothing: skipping it draws nothing */
        }
    }
    if (!g_hud2_on || !g_site_c2) return 0;
    const int w = hud_world(o);
    if (w & 4) return 0;                              /* menus: the menu2 entries decide */
    const int k = two_views ? draw_view_k(v) : 0;
    if (k < 0) return 0;
    if (ms_now_c() - g_hud_ms >= 10000u) {
        g_hud_ms = ms_now_c();
        if (g_hud_hidden[0] || g_hud_hidden[1])
            fprintf(stderr, "[coop] hud2: draws/10s kept out of P1's view %u (P2's HUD), out of P2's view %u (P1's HUD) | P2 widget classes %d | meters on frame swap %d, swapped updates %u\n",
                    g_hud_hidden[0], g_hud_hidden[1], g_nseen2, g_nhm, g_meter_swaps);
        g_hud_hidden[0] = g_hud_hidden[1] = 0; g_meter_swaps = 0;
    }
    if ((w & 3) == 2) {
        seen2_add(rd32(o), o);
        if (k == 0) { g_hud_hidden[0]++; return 1; }
        return 0;
    }
    if ((w & 3) == 1 && k == 1 && seen2(rd32(o))) { g_hud_hidden[1]++; return 1; }
    return 0;
}

/* docs/coop/REMOTE_VIDEO.md: PS3RECOMP_COOP_REMOTE=host. While a friend receives P2's view
 * (cv_host_alternate) and the local split is off, the frames alternate the same way; the backend
 * sends the odd ones to the encoder and keeps them off this window (rsx_capture.h HIDDEN). */
static int on_render_driver(ppu_context* c)
{
    if (t_in_rdrv || coop_tid() != g_game_tid || (uint32_t)c->gpr[3] != RMGR) return 0;
    coop_ally_frame();   /* the ally body's head, after the update (ALLIES.md 10.8) */
    const int remote = g_remote_on && !g_split_on && !g_alt_broken && cv_host_alternate();
    if (remote != g_remote_alt) {
        g_remote_alt = remote;
        if (!remote && !g_split_on) g_rsx_split_view = -1;   /* the whole window again, nothing hidden */
        g_split_k = 0; hud_flip(0);
        fprintf(stderr, "[coop] remote: %s\n", remote ? "stream up: odd frames render through v2 for the friend"
                                                       : "stream down: P1's view every frame");
    }
    if (!g_split_on && !remote) { hud_flip(0); return 0; }
    const uint32_t v1 = rd32(DEF_VIEW), v2 = g_v2;
    const char* why = split_check(v1, v2);
    if (why != g_split_why) {
        fprintf(stderr, "[coop] split: %s\n", why ? why : "on: odd frames render through v2");
        g_split_why = why;
    }
    const int k = why ? 0 : g_split_k;
    if (!why) { split_fix_aspect(c, 0, v1); split_fix_aspect(c, 1, v2); }
    uint32_t s_head = 0, s_tail = 0, s_next = 0, s_prev = 0;
    if (k) {
        s_head = rd32(RLIST); s_tail = rd32(RLIST_TAIL); s_next = rd32(v2 + 0x2F4); s_prev = rd32(v2 + 0x2F8);
        wr32(v2 + 0x2F4, 0); wr32(v2 + 0x2F8, 0);
        wr32(RLIST, v2); wr32(RLIST_TAIL, v2);
        wr32(DEF_VIEW, v2);
    }
    menu2_tick(c);
    g_m2_v1 = v1; g_m2_cur_k = k;                     /* M5: the view this driver call draws */
    t_in_rdrv = 1;
    const int ran = coop_call_addr(c, 0x002D07CCu);
    t_in_rdrv = 0;
    int clean = 1;
    if (k) {
        clean = rd32(RLIST) == v2 && rd32(RLIST_TAIL) == v2 && rd32(v2 + 0x2F4) == 0 && rd32(DEF_VIEW) == v2;
        wr32(RLIST, s_head); wr32(RLIST_TAIL, s_tail);
        wr32(v2 + 0x2F4, s_next); wr32(v2 + 0x2F8, s_prev);
        wr32(DEF_VIEW, v1);
    }
    if (!ran) {     /* nothing ran: the lifted body runs after this returns 0, with the lists as they were */
        fprintf(stderr, "[coop] split: 0x002D07CC is not in coop_call_addr: split off\n");
        g_split_on = 0; g_alt_broken = 1; g_rsx_split_view = -1; hud_flip(0);
        return 0;
    }
    if (!clean) {   /* the frame changed the list or the default view under us: ours are back, and split stops */
        fprintf(stderr, "[coop] split: the render driver changed the list during a v2 frame: split off\n");
        g_split_on = 0; g_alt_broken = 1; g_rsx_split_view = -1; hud_flip(0);
        return 1;
    }
    if (!why) {
        /* The view this frame did not draw still gets its per-frame snapshot (CView::vf21, which the
         * driver runs at its end for the listed views only): the snapshot is two slots indexed by the
         * frame parity ([0x9D3DF4]), so with strict alternation each view would only ever refresh one
         * of its two slots and leave the other as it was when the split began. */
        const uint32_t other = k ? v1 : v2;
        ppu_context saved = *c;
        c->gpr[3] = other;
        coop_call_addr(c, 0x00440808u);
        *c = saved;
    }
    for (int v = 0; v < 2; v++) {
        const uint32_t w = v ? v2 : v1;
        if (w && ok(w, 0x180)) { g_split_org[v][0] = rdf(w + 0x170); g_split_org[v][1] = rdf(w + 0x174); g_split_org[v][2] = rdf(w + 0x178); }
    }
    if (why) g_split_held++; else { g_split_n[k]++; g_split_k ^= 1; }
    hud_flip(why ? 0 : g_split_k);                    /* SPLIT_UI.md: the next frame's player's meter state */
    /* no second view at all: the whole window as before; a frame held back for a moment: P1's half */
    g_split_hist[g_split_seq & 3u] = (int8_t)(why && !(g_view2_ready && v2) ? -1 : k);
    g_rsx_split_view = g_split_hist[(g_split_seq - (uint32_t)g_split_lag) & 3u];
    g_split_seq++;
    if (ms_now_c() - g_split_ms >= 5000u) {
        g_split_ms = ms_now_c();
        fprintf(stderr, "[coop] split: frames/5s P1 %u P2 %u held %u | flip tag %d (lag %d) | x/y v1 %.3f v2 %.3f (want %.3f, fixes %u/%u) | v1 eye (%.0f,%.0f,%.0f) v2 eye (%.0f,%.0f,%.0f)\n",
                g_split_n[0], g_split_n[1], g_split_held, g_rsx_split_view, g_split_lag,
                ok(v1, 0x2B0) && rdf(v1 + 0x2AC) > 0 ? rdf(v1 + 0x2A8) / rdf(v1 + 0x2AC) : 0.0f,
                v2 && ok(v2, 0x2B0) && rdf(v2 + 0x2AC) > 0 ? rdf(v2 + 0x2A8) / rdf(v2 + 0x2AC) : 0.0f,
                g_split_aspect, g_split_fov_fix[0], g_split_fov_fix[1],
                ok(v1, 0xB0) ? rdf(v1 + 0xA0) : 0.0f, ok(v1, 0xB0) ? rdf(v1 + 0xA4) : 0.0f, ok(v1, 0xB0) ? rdf(v1 + 0xA8) : 0.0f,
                v2 && ok(v2, 0xB0) ? rdf(v2 + 0xA0) : 0.0f, v2 && ok(v2, 0xB0) ? rdf(v2 + 0xA4) : 0.0f, v2 && ok(v2, 0xB0) ? rdf(v2 + 0xA8) : 0.0f);
        if (g_coop_split_probe) {
            float ox, oy, oz; memcpy(&ox, (const void*)&g_split_odd_bits[0], 4); memcpy(&oy, (const void*)&g_split_odd_bits[1], 4); memcpy(&oz, (const void*)&g_split_odd_bits[2], 4);
            fprintf(stderr, "[coop] split probe: ec5f camera-relative jobs/5s with v1's origin %u, v2's %u, neither %u (last (%.0f,%.0f,%.0f)) | origins v1 (%.0f,%.0f,%.0f) v2 (%.0f,%.0f,%.0f) | frame slot %u\n",
                    __atomic_exchange_n(&g_split_jobs[0], 0u, __ATOMIC_RELAXED), __atomic_exchange_n(&g_split_jobs[1], 0u, __ATOMIC_RELAXED),
                    __atomic_exchange_n(&g_split_jobs[2], 0u, __ATOMIC_RELAXED), ox, oy, oz,
                    g_split_org[0][0], g_split_org[0][1], g_split_org[0][2], g_split_org[1][0], g_split_org[1][1], g_split_org[1][2], rd32(0x9D3DF4u));
        }
        g_split_n[0] = g_split_n[1] = 0; g_split_held = 0;
    }
    return 1;
}

/* ---- screen fills per view (docs/coop/SPLIT_UI.md 16), PS3RECOMP_COOP_FILL2 (on with the split or the
 * stream; 0 = off) ----
 * A triggered CFill (func_00104DB0) goes on the active list {head 0x9D67A0, tail +4} (next +0x2B0, prev
 * +0x2B4, on +0x2A4). Once a frame, after the render driver, func_0042C680 runs func_00105E30, which starts
 * from the base state 0x9D25E0, blends every listed fill into it (func_00105124, which also ends a fill whose
 * time is over: func_001048A4) and writes the post-process state at 0x9D24E0..0x9D25E0 that the next frame
 * draws with [code]. The split draws one view a frame, alternating, so this blend leaves out the fills of the
 * player whose view the next frame is not: the hero's DAMAGE_SCREEN_FILL / WATER_DAMAGE_SCREEN_FILL / +0x260C
 * of that hero, a fill under a menu that player owns (menu2), a fill of that player's HUD container (C1 for
 * hero 1, C2 for P2's copy). Level fills and fills under menus nobody owns stay in both views. The left-out
 * fills go back in their places right after; one the blend ended stays out, one triggered meanwhile stays at
 * the end. */
#define FILL_LIST 0x9D67A0u
#define FILL_MAX  64
static int g_fill2_on = 1;
static __thread int t_in_fill;
static uint32_t g_fill_seen[48]; static int g_fill_nseen;
static uint32_t g_fill_left[2], g_fill_ms;   /* blends with fills left out, by the view drawn next */
static int fill_owner(uint32_t f, const char** why)
{
    static const uint32_t slot[3] = { 0x2604u, 0x2608u, 0x260Cu };
    int by = 0;
    for (int s = 0; s < 3; s++) {
        if (g_hero && ok(g_hero, 0x2610) && rd32(g_hero + slot[s]) == f) by |= 1;
        if (g_puppet_ref && ok(g_puppet_ref, 0x2610) && rd32(g_puppet_ref + slot[s]) == f) by |= 2;
    }
    if (by == 1 || by == 2) { *why = "the hero's screen fill"; return by; }
    uint32_t p = f;
    for (int i = 0; i < 12 && ok(p, 0x20); i++, p = rd32(p + 0x1C)) {
        if (!is_cmenu(p)) continue;
        for (int e = 0; e < M2_MAX; e++) {
            if (!g_m2[e].menu || !g_m2[e].owner) continue;
            int mine = g_m2[e].menu == p;
            for (int k = 0; k < g_m2[e].nkids && !mine; k++) mine = g_m2[e].kids[k] == p;
            if (mine) { *why = "under a menu the player owns"; return g_m2[e].owner; }
        }
        *why = "under a menu nobody owns"; return 0;
    }
    const int w = hud_world(f) & 3;
    *why = w == 1 ? "hero 1's HUD (C1)" : w == 2 ? "P2's HUD (C2)" : "level";
    return w;
}
static void fill_link(const uint32_t* l, int n)
{
    wr32(FILL_LIST, n ? l[0] : 0); wr32(FILL_LIST + 4, n ? l[n - 1] : 0);
    for (int i = 0; i < n; i++) { wr32(l[i] + 0x2B0, i + 1 < n ? l[i + 1] : 0); wr32(l[i] + 0x2B4, i ? l[i - 1] : 0); }
}
/* func_00105E30(list = 0x9D67A0) */
static int on_fill_blend(ppu_context* c)
{
    if (t_in_fill || !g_fill2_on || !g_puppet_ref || (uint32_t)c->gpr[3] != FILL_LIST || coop_tid() != g_game_tid) return 0;
    if (!g_split_on && !g_remote_alt) return 0;
    const int next = g_split_why ? 1 : g_split_k + 1, drop = 3 - next;   /* the player whose view the next frame draws */
    uint32_t all[FILL_MAX], kept[FILL_MAX]; int own[FILL_MAX], n = 0, nk = 0;
    for (uint32_t f = rd32(FILL_LIST); f; f = rd32(f + 0x2B0)) {
        if (n == FILL_MAX || !ok(f, 0x2C0)) return 0;              /* not a list we can walk: left to the game */
        const char* why = "";
        own[n] = fill_owner(f, &why);
        int seen = 0; for (int i = 0; i < g_fill_nseen && !seen; i++) seen = g_fill_seen[i] == f;
        if (!seen && g_fill_nseen < 48) {
            g_fill_seen[g_fill_nseen++] = f;
            fprintf(stderr, "[coop] fill2: screen fill 0x%08X (fade in %.2f s, peak %.2f s, out %.2f s) on: %s, %s\n", f,
                    rdf(f + 0x160), rdf(f + 0x164), rdf(f + 0x168), own[n] ? (own[n] == 1 ? "P1's view only" : "P2's view only") : "both views", why);
        }
        if (own[n] != drop) kept[nk++] = f;
        all[n++] = f;
    }
    if (nk == n) return 0;
    for (int i = 0; i < n; i++) if (own[i] == drop) { wr32(all[i] + 0x2B0, 0); wr32(all[i] + 0x2B4, 0); }   /* an untrigger meanwhile unlinks it cleanly */
    fill_link(kept, nk);
    const uint64_t lr = c->lr;
    t_in_fill = 1; const int ran = coop_call_addr(c, 0x00105E30u); t_in_fill = 0;
    /* back: the listed order, minus what ended (+0x2A4 0), plus what got triggered meanwhile */
    uint32_t fin[FILL_MAX * 2]; int nf = 0;
    for (int i = 0; i < n; i++) if (vm_base[all[i] + 0x2A4]) fin[nf++] = all[i];
    for (uint32_t f = rd32(FILL_LIST), g = 0; f && g < FILL_MAX && nf < FILL_MAX * 2 && ok(f, 0x2C0); f = rd32(f + 0x2B0), g++) {
        int had = 0; for (int i = 0; i < n && !had; i++) had = all[i] == f;
        if (!had && vm_base[f + 0x2A4]) fin[nf++] = f;
    }
    fill_link(fin, nf);
    if (!ran) { fprintf(stderr, "[coop] fill2: 0x00105E30 is not in coop_call_addr: fills in both views\n"); g_fill2_on = 0; return 0; }
    c->lr = lr;
    g_fill_left[next - 1]++;
    if (ms_now_c() - g_fill_ms >= 5000u) {
        g_fill_ms = ms_now_c();
        fprintf(stderr, "[coop] fill2: blends with the other player's fills left out: for P1's view %u, for P2's view %u (5 s)\n", g_fill_left[0], g_fill_left[1]);
        g_fill_left[0] = g_fill_left[1] = 0;
    }
    return 1;
}

/* PS3RECOMP_COOP_TEST_HURT=<file> (test only): a line "<player 1|2> <fraction of max hit points>" in the file
 * gives that hero a hit's two screen-side effects, the file is emptied, and the hit points are logged before and
 * 1 s later: its HIT_POINTS lowered by the fraction of MAX_HIT_POINTS (CStep::set_CURRENT_HIT_POINTS 0x6ABD84;
 * the HUD's low-health effects read it) and its DAMAGE_SCREEN_FILL (+0x2604) triggered with func_00104DB0, the
 * call CHero::vf50 makes on a hit (0x14DC14). A damage record of its own (func_0030EA4C, kind 1, no source)
 * never reached CHero::vf49 in the harness (SPLIT_UI.md 16). */
static const char* g_hurt_file; static uint32_t g_hurt_poll, g_hurt_ms, g_hurt_hero; static float g_hurt_hp;
static void hurt_test_tick(ppu_context* c, uint32_t hero, uint32_t cl)
{
    if (!g_hurt_file) return;
    const uint32_t now = ms_now_c();
    if (g_hurt_ms && now - g_hurt_ms >= 1000u) {
        fprintf(stderr, "[coop] hurt test: P%d hit points %.1f -> %.1f 1 s later\n", g_hurt_hero == hero ? 1 : 2, g_hurt_hp, ok(g_hurt_hero, 0x7E0) ? rdf(g_hurt_hero + 0x7C0) : -1.0f);
        g_hurt_ms = 0;
    }
    if (now - g_hurt_poll < 100u) return;
    g_hurt_poll = now;
    FILE* f = fopen(g_hurt_file, "r"); if (!f) return;
    int p = 0; float fr = 0.0f; const int got = fscanf(f, "%d %f", &p, &fr); fclose(f);
    if (got != 2) return;
    f = fopen(g_hurt_file, "w"); if (f) fclose(f);
    const uint32_t h = p == 1 ? hero : p == 2 ? cl : 0;
    if (!ok(h, 0x2610) || fr <= 0.0f || fr >= 1.0f) { fprintf(stderr, "[coop] hurt test: '%d %.2f' ignored (player 1 or 2, fraction 0..1)\n", p, fr); return; }
    const float mx = rdf(h + 0x7BC);
    g_hurt_hero = h; g_hurt_hp = rdf(h + 0x7C0); g_hurt_ms = now | 1u;
    const uint32_t fill = rd32(h + 0x2604);
    ppu_context s = *c;
    t_in_puppet = 1;
    c->gpr[2] = GAME_TOC; c->gpr[3] = h; c->fpr[1] = g_hurt_hp - mx * fr;
    const int hp = coop_call_addr(c, 0x006ABD84u); *c = s;
    int fl = 0;
    if (ok(fill, 0x2C0)) { c->gpr[2] = GAME_TOC; c->gpr[3] = fill; fl = coop_call_addr(c, 0x00104DB0u); *c = s; }
    t_in_puppet = 0;
    fprintf(stderr, "[coop] hurt test: P%d hit for %.0f%% of %.1f: hit points %.1f -> %.1f%s | DAMAGE_SCREEN_FILL 0x%08X %s\n", p, fr * 100.0f, mx, g_hurt_hp,
            rdf(h + 0x7C0), hp ? "" : " (0x006ABD84 not in coop_call_addr)", fill, fl ? "triggered" : ok(fill, 0x2C0) ? "not triggered (0x00104DB0 not in coop_call_addr)" : "none on this hero");
}

/* Test of the put-back while P1 is in the air (AUTOPLAY_FINDINGS.md 8; tests/coop_ui_test.sh CASES=putback).
 * PS3RECOMP_COOP_TEST_PUTBACK=1: each time P1 has had no ground (+0x390) for 100 ms, a put-back is asked twice,
 * 500 ms apart, through the leash's own guards; =old asks the same with the rule before ce9dea7 (P1's spot as
 * it is, no 2 s spacing) to show what the case catches. For 3 s from the first ask P2's z is followed: lowest
 * and highest z against P1's last grounded z, the largest rise in one frame, frames without ground, and one
 * line [coop] putback test: ... verdict ok/FAIL (under the map: 300 cm below that z with no ground; a
 * launch: a rise over 400 cm in one frame or 1500 cm above it). */
static struct { uint32_t air_ms, ask_ms, t0, n_ep, frames, noground; int asks, ep_asks, placed, refused, air_target; float gz, zmin, zmax, rise, zlast, tz; } g_pb;
static int putback_test_ask(uint32_t hero)
{
    if (!g_pbt) return 0;
    const uint32_t now = ms_now_c();
    if (rd32(hero + 0x390)) { g_pb.air_ms = 0; g_pb.asks = 0; return 0; }
    if (!g_pb.air_ms) { g_pb.air_ms = now | 1u; return 0; }
    if (now - g_pb.air_ms < 100u || g_pb.asks >= 2 || (g_pb.asks && now - g_pb.ask_ms < 500u) || g_pb.n_ep >= 6) return 0;
    if (!g_pb.asks && g_pb.t0) return 0;      /* the last episode's 3 s are still followed */
    g_pb.ask_ms = now; g_pb.asks++; g_pb.ep_asks++;
    return 1;
}
static void putback_test_follow(uint32_t cl)
{
    if (!g_pbt || !g_pb.t0) return;
    const float z = rdpos(cl, 2);
    if (g_pb.frames++) { if (z - g_pb.zlast > g_pb.rise) g_pb.rise = z - g_pb.zlast; }
    g_pb.zlast = z;
    if (z < g_pb.zmin) g_pb.zmin = z;
    if (z > g_pb.zmax) g_pb.zmax = z;
    if (!rd32(cl + 0x390)) g_pb.noground++;
    if (ms_now_c() - g_pb.t0 < 3000u) return;
    const int under = g_pb.zmin < g_pb.gz - 300.0f && !rd32(cl + 0x390), sky = g_pb.rise > 400.0f || g_pb.zmax > g_pb.gz + 1500.0f;
    const int midair = g_pb.air_target && fabsf(g_pb.tz - (g_pb.gz + 50.0f)) > 1.0f;
    fprintf(stderr, "[coop] putback test: episode %u (%s rule): asks %d, placed %d, refused %d | P1's grounded z %.0f, target z %.0f%s | P2 z %.0f..%.0f over 3 s, "
            "largest rise in a tick %.0f cm, %u/%u ticks without ground, ground now 0x%08X -> %s\n",
            g_pb.n_ep, g_pbt == 2 ? "old" : "current", g_pb.ep_asks, g_pb.placed, g_pb.refused, g_pb.gz, g_pb.tz, g_pb.air_target ? " (P1 in the air)" : "",
            g_pb.zmin, g_pb.zmax, g_pb.rise, g_pb.noground, g_pb.frames, rd32(cl + 0x390),
            under ? "FAIL under the map" : sky ? "FAIL launched" : midair ? "FAIL target is P1's mid-air spot" : "ok");
    g_pb.t0 = 0;
}

/* stream mode: one camera, so the clone may not wander off screen: teleport it back when too far */
static void stream_leash(ppu_context* c, uint32_t hero, uint32_t cl)
{
    putback_test_follow(cl);
    const int forced = putback_test_ask(hero);
    if (forced && !g_pb.t0) {
        g_pb.t0 = ms_now_c() | 1u; g_pb.n_ep++; g_pb.placed = g_pb.refused = 0; g_pb.ep_asks = 1; g_pb.air_target = 0; g_pb.frames = g_pb.noground = 0; g_pb.rise = 0;
        g_pb.gz = g_p1_ground_have ? g_p1_ground_pos[2] : rdpos(hero, 2); g_pb.zmin = g_pb.zmax = rdpos(cl, 2);
    }
    float dx = rdpos(cl, 0) - rdpos(hero, 0), dy = rdpos(cl, 1) - rdpos(hero, 1), dz = rdpos(cl, 2) - rdpos(hero, 2);
    const float d2 = dx * dx + dy * dy;
    const uint32_t ground = rd32(cl + 0x390);
    /* split screen: the streaming situation when P2 stands on nothing far from P1 -- the ground
     * under it not loaded (docs/coop/SPLIT_SCREEN.md section 4, E3): one line when it starts after
     * 1.5 s without ground, one when the ground is back */
    if (g_split_on) {
        static uint32_t lost_ms; static int said;
        if (ground == 0) {
            if (!lost_ms) lost_ms = ms_now_c() | 1u;
            if (!said && ms_now_c() - lost_ms > 1500u) {
                said = 1;
                fprintf(stderr, "[coop] split: P2 without ground for 1.5 s at %.0f cm from P1 on the plane (z %.0f, dz %.0f)\n",
                        sqrtf(d2), rdpos(cl, 2), dz);
            }
        } else {
            if (said) fprintf(stderr, "[coop] split: P2 has ground again (0x%08X) at %.0f cm from P1\n", ground, sqrtf(d2));
            lost_ms = 0; said = 0;
        }
    }
    /* height too: a clone falling under the map right below the hero is never far on the plane.
     * In split screen P2 may well stand 8 m below P1 (a street under a roof): there the fall rule
     * also needs P2 to have no ground. */
    const int falling = dz <= -800.0f && (!g_split_on || ground == 0);
    if (d2 < g_leash * g_leash && !falling && !forced) return;
    /* one put-back per 2 s: the second one of the sky case came 1 s after the first, measured against a
     * P1 still falling [AUTOPLAY_FINDINGS.md 8]; and none while P1 itself has no ground and no grounded
     * spot is known yet */
    static uint32_t last_ms;
    if (g_pbt != 2) {
        const int spaced = last_ms && ms_now_c() - last_ms < 2000u, blind = rd32(hero + 0x390) == 0 && !g_p1_ground_have;
        if (spaced || blind) {
            if (forced) { g_pb.refused++; fprintf(stderr, "[coop] putback test: ask %d refused (%s)\n", g_pb.asks, spaced ? "2 s spacing" : "no grounded spot of P1 yet"); }
            return;
        }
    }
    last_ms = ms_now_c();
    if (forced) {                             /* where place_clone puts P2, read the way it does */
        g_pb.placed++; g_pb.air_target = rd32(hero + 0x390) == 0;
        g_pb.tz = (g_pb.air_target && g_p1_ground_have && g_pbt != 2 ? g_p1_ground_pos[2] : rdpos(hero, 2)) + 50.0f;
    }
    place_clone(c, hero, cl, 250.0f);
    fprintf(stderr, "[coop] stream: clone was %.0f cm away (dz %.0f), put back beside the hero%s -> z %.0f ground 0x%08X\n",
            sqrtf(dx * dx + dy * dy + dz * dz), dz, rd32(hero + 0x390) ? "" : g_pbt == 2 ? " (P1 in the air: the test's old rule, at P1's spot)" : " (P1 in the air: at P1's last grounded spot)", rdpos(cl, 2), rd32(cl + 0x390));
}


/* docs/coop/CLONE_RUN.md: the solver only steps a character whose state (+0xA8) is 1; a hero
 * born still sits at 0 and the run skill never wakes it. CSo::vf37(obj, 1) does. */
static uint32_t g_wakes;
/* G1 (CLONE_SPAWN_INIT.md): the hero's init script claims a pad for its owner. On the clone that
 * would take pad 0 from hero 1: that claim (r4 = 0) is refused. Our own claim (r4 = 1) and the
 * release (r4 = -1, on death or unspawn: BUG_HUNT.md H2, it left PAD1+0x600 on a dead clone) go through. */
static int on_claim_pad(ppu_context* x)
{
    uint32_t o = (uint32_t)x->gpr[3];
    if (!o || (uint32_t)x->gpr[4] != 0u) return 0;
    if (o != g_puppet_ref && !(t_in_spawn && o != g_hero)) return 0;   /* during the site spawn the new hero has no address yet */
    g_vf79_blocked++;
    fprintf(stderr, "[coop] clone: blocked a pad claim r4=%u lr=0x%08X\n", (uint32_t)x->gpr[4], (uint32_t)x->lr);
    x->gpr[3] = 0;
    return 1;
}
/* ---- the end of a clone: world reset, lost clone (BUG_HUNT.md H3, H5, M2) ----
 * view2 holds an extra ref on v2 and cam2 and sits on pad 1's view list; the site spawn's container C2
 * holds the ref the spawn handed to SITE_OUT. All three outlived the world: pad 1 kept the old v2, so
 * view2_setup of the next world stopped at "pad 1 already has a view" and split/online never came back,
 * and cam2's subject was the dead clone. At the reset itself (inside CHero::CHero) only cam2's subject is
 * cleared; the rest is torn down on the next frame tick, on the game thread, outside the constructor. */
static uint32_t g_td_v2, g_td_cam2, g_td_c2, g_td_c2_vt; static const char* g_td_why;
static void v2_unhold(uint32_t o) { uint32_t r = rd32(o + 4); if (r > 1u && r < 0x10000u) wr32(o + 4, r - 1); }
static void coop_teardown(ppu_context* c)
{
    const uint32_t v2 = g_td_v2, cam2 = g_td_cam2, c2 = g_td_c2;
    g_td_v2 = g_td_cam2 = g_td_c2 = 0;
    char b[256]; int n = 0;
    if (v2) {
        const int vok = ok(v2, 0x8A00) && rd32(v2) == VT_CVIEW;
        if (vok && (int)rd32(v2 + 0x30C) == 1) {
            v2_call(c, 0x0043E250u, v2, 0xFFFFFFFFu, 0);          /* off pad 1's view list, as CView::set_joyid(-1) */
            n += snprintf(b + n, sizeof b - (size_t)n, "v2 0x%08X off pad 1 (pad1 views now 0x%08X)", v2, rd32(PAD1 + 0x67C));
        } else if (rd32(PAD1 + 0x67C) == v2 && rd32(PAD1 + 0x680) == v2) {
            wr32(PAD1 + 0x67C, 0); wr32(PAD1 + 0x680, 0);          /* v2 gone but still the only entry: the list emptied by hand */
            n += snprintf(b + n, sizeof b - (size_t)n, "v2 0x%08X gone (vt 0x%08X), pad 1's list emptied", v2, ok(v2, 4) ? rd32(v2) : 0);
        } else n += snprintf(b + n, sizeof b - (size_t)n, "v2 0x%08X vt 0x%08X joyid %d, pad1 views 0x%08X: left", v2, ok(v2, 4) ? rd32(v2) : 0, vok ? (int)rd32(v2 + 0x30C) : -9, rd32(PAD1 + 0x67C));
        if (cam2 && ok(cam2, 0x350) && rd32(cam2) == VT_CCMSTD) { v2_unhold(cam2); v2_call(c, 0x001B1AC8u, cam2, 0, 0); n += snprintf(b + n, sizeof b - (size_t)n, ", cam2 unspawned"); }
        if (vok) { v2_unhold(v2); v2_call(c, 0x001B1AC8u, v2, 0, 0); n += snprintf(b + n, sizeof b - (size_t)n, ", v2 unspawned"); }
    }
    if (c2) {
        /* the container is a spawn block (ref at +0xC, func_001B2614/func_001B2624, as v2_spawn's blocks) */
        const uint32_t r0 = ok(c2, 0x30) ? rd32(c2 + 0xC) : 0;
        if (ok(c2, 0x30) && rd32(c2) == g_td_c2_vt && r0 >= 1u && r0 < 0x1000u) {
            v2_call(c, 0x001B2624u, c2, 0, 0);
            n += snprintf(b + n, sizeof b - (size_t)n, "%sC2 0x%08X released (ref %u -> %u)", n ? ", " : "", c2, r0, ok(c2, 0x10) ? rd32(c2 + 0xC) : 0);
        } else n += snprintf(b + n, sizeof b - (size_t)n, "%sC2 0x%08X not released (vt 0x%08X, was 0x%08X, ref %u)", n ? ", " : "", c2, ok(c2, 4) ? rd32(c2) : 0, g_td_c2_vt, r0);
    }
    if (n) fprintf(stderr, "[coop] teardown (%s): %s\n", g_td_why ? g_td_why : "?", b);
}
static int g_puppet_cfg, g_skills_cfg;   /* what the environment asked for, to start over in a new world */
static uint32_t g_down_ms;               /* H1: P2 is down, respawn pending since */
static void hud_reset(void);
static void m2_reset_all(void);
/* the clone's state dropped; its objects go on the next tick (coop_teardown) */
static void clone_forget(const char* why)
{
    if (g_lo_in == 2) lo_use(1);                       /* BUG_HUNT.md M1: S back to P1's before anything else reads or saves it */
    g_p1_ground_have = 0;                             /* a grounded spot of the old world is no target in the new one */
    if (g_v2 || g_site_c2) {
        g_td_v2 = g_v2; g_td_cam2 = g_cam2; g_td_c2 = g_site_c2; g_td_c2_vt = g_site_c2_vt; g_td_why = why;
        if (g_cam2 && ok(g_cam2, 0x350) && rd32(g_cam2) == VT_CCMSTD && rd32(g_cam2 + 0x11C) == g_puppet_ref) wr32(g_cam2 + 0x11C, 0);   /* no dead subject */
    }
    if (g_site_c2) wr32(SITE_OUT, 0);
    g_puppet = 0; g_puppet_ref = 0; g_shadow_ok = 0; g_site_c2 = 0; g_site_c2_vt = 0;
    g_v2 = 0; g_cam2 = 0; g_view2_done = 0; g_view2_ms = 0; g_view2_ready = 0;
    g_skills_log_ms = 0; g_cam_have = 0; g_yaw_have = 0; g_down_ms = 0;
    m2_reset_all();
    hud_reset();
}
static void coop_world_reset(void)
{
    clone_forget("new world");
    g_puppet_on = g_puppet_cfg; g_skills_mode = g_skills_cfg;
    g_pairs_dropped = 0;
}

/* ---- BUG_HUNT.md H1: P2 does not die the game's way ----
 * The clone came out of hero 1's own CHeroSite, so its death went down the hero's death road and the
 * level was rebuilt for both (play-20261112-191707.log: 9 "new world" in 8 min, each after the clone's
 * pad release from CPo::vf19). The roads into it [code]: CHero::DIE (script) -> func_0014E62C ->
 * func_00170270 -> gun state 28 then 17 (func_0016D36C, the CHeroGunSkill state machine; 17 is the
 * death state that func_00170270 ends in, and CHeroGunSkill::vf25 sets on an event); CStep::DIE_IMMEDIATE
 * -> func_003454E8; damage -> CHero::vf49 (0x14BB94) lowers HIT_POINTS (+0x7C0), dead at or under the
 * threshold +0x7D0 (CStep::get_SHOULD_BE_DEAD). For the clone: state 17 and DIE_IMMEDIATE are refused,
 * damage that leaves it at the threshold puts it "down" with its hit points back to MAX_HIT_POINTS
 * (+0x7BC), and PS3RECOMP_COOP_RESPAWN_MS later (default 2000, held invulnerable meanwhile) it is put
 * back beside P1. What a level script does on its own death check is not covered (SPLIT_UI.md). */
static int g_respawn_ms = 2000;
static uint32_t g_down_n, g_down_refused; static const char* g_down_why;
static void clone_refill(uint32_t cl)
{
    if (!ok(cl, 0x7E0)) return;
    const float mx = rdf(cl + 0x7BC);
    if (mx > 0.0f && rdf(cl + 0x7C0) < mx) wrf(cl + 0x7C0, mx);
}
static int clone_hp_dead(uint32_t cl) { return ok(cl, 0x7E0) && rdf(cl + 0x7C0) <= rdf(cl + 0x7D0); }
static void clone_down(uint32_t cl, const char* why, uint32_t lr)
{
    if (!g_down_ms) {
        g_down_ms = ms_now_c() | 1u; g_down_why = why; g_down_n++;
        fprintf(stderr, "[coop] P2 down (%s, lr=0x%08X): hit points %.1f / %.1f (dead at %.1f) -> refilled, respawn beside P1 in %d ms (downs %u)\n",
                why, lr, rdf(cl + 0x7C0), rdf(cl + 0x7BC), rdf(cl + 0x7D0), g_respawn_ms, g_down_n);
    }
    clone_refill(cl);
}
/* func_0016D36C(gun r3, state r4) */
static int on_gun_state(ppu_context* x)
{
    const uint32_t cl = g_puppet_ref, gun = (uint32_t)x->gpr[3];
    if (!cl || (uint32_t)x->gpr[4] != 17u || !ok(gun, 0x20) || rd32(gun + 0x1C) != cl) return 0;
    if (g_down_refused++ < 8) fprintf(stderr, "[coop] P2's gun asked for state 17 (death) lr=0x%08X, hit points %.1f: refused\n", (uint32_t)x->lr, rdf(cl + 0x7C0));
    clone_down(cl, "gun death state", (uint32_t)x->lr);
    return 1;                                            /* the state machine is not run: the gun stays as it was */
}
/* func_003454E8(step r3, kind r4): CStep::DIE_IMMEDIATE's body */
static int on_die_immediate(ppu_context* x)
{
    const uint32_t cl = g_puppet_ref;
    if (!cl || (uint32_t)x->gpr[3] != cl) return 0;
    clone_down(cl, "DIE_IMMEDIATE", (uint32_t)x->lr);
    return 1;
}
/* CHero::vf49 (0x14BB94), damage taken; also the BLEED observer's spot */
static int g_bleed_on;
static __thread int t_in_damage;
static int on_hero_damage(ppu_context* x)
{
    const uint32_t h = (uint32_t)x->gpr[3], cl = g_puppet_ref;
    if (g_bleed_on && cl && (h == g_hero || h == cl))
        fprintf(stderr, "[bleed] damage to %s lr=0x%08X\n", h == g_hero ? "P1" : "P2", (uint32_t)x->lr);
    if (!cl || h != cl || t_in_damage) return 0;
    if (g_down_ms) { clone_refill(cl); return 1; }     /* down: no damage until the respawn */
    const uint64_t lr = x->lr;
    t_in_damage = 1; const int ran = coop_call_addr(x, 0x0014BB94u); t_in_damage = 0;
    if (!ran) return 0;
    x->lr = lr;
    if (clone_hp_dead(cl)) clone_down(cl, "hit points", (uint32_t)lr);
    return 1;
}
/* once a frame (puppet_tick): the hit point floor, and the respawn when due */
static void clone_down_tick(ppu_context* c, uint32_t hero, uint32_t cl)
{
    if (!cl || !ok(cl, 0x7E0)) return;
    if (!g_down_ms && clone_hp_dead(cl)) clone_down(cl, "hit points at the frame", 0);
    if (!g_down_ms) return;
    clone_refill(cl);
    if (ms_now_c() - g_down_ms < (uint32_t)g_respawn_ms) return;
    place_clone(c, hero, cl, 250.0f);
    clone_refill(cl);
    fprintf(stderr, "[coop] P2 respawned beside P1 (%s) at (%.0f,%.0f,%.0f), hit points %.1f\n",
            g_down_why ? g_down_why : "?", rdpos(cl, 0), rdpos(cl, 1), rdpos(cl, 2), rdf(cl + 0x7C0));
    g_down_ms = 0;
}
/* P2 pushes the stick and goes nowhere: PS3RECOMP_COOP_UNSTICK_MS (6000; 0 = off) of a pushed stick
 * (gaps under 1 s forgiven) with the clone within 50 cm of where it was -> beside P1. The log names
 * the pad the clone reads (+2B4) and pad 1's focus, so a stolen focus (focus_sweep's case) shows apart
 * from a body stuck in the ground (z -23 below a z 16 floor, /tmp/coop_host_live.log 12/11). */
static int g_unstick_ms = 6000;
static uint32_t g_us_t0, g_us_last; static float g_us_x, g_us_y, g_us_z; static uint32_t g_unsticks;
static void clone_unstick_tick(ppu_context* c, uint32_t hero, uint32_t cl)
{
    if (g_unstick_ms <= 0 || !cl || !ok(cl, 0x2B8) || g_down_ms || g_m2_frozen) { g_us_t0 = 0; return; }   /* not while the world is paused */
    for (int i = 0; i < M2_MAX; i++) if (g_m2[i].menu && g_m2[i].owner == 2) { g_us_t0 = 0; return; }   /* the stick drives a menu */
    const uint32_t now = ms_now_c();
    const float sx = rdf(PAD1 + 4), sy = rdf(PAD1 + 8), x = rdpos(cl, 0), y = rdpos(cl, 1), zz = rdpos(cl, 2);
    if (sx * sx + sy * sy < 0.25f) { if (g_us_t0 && now - g_us_last > 1000u) g_us_t0 = 0; return; }
    /* 3D: climbing a wall moves z, not x/y [AUTOPLAY_FINDINGS.md 4: 16 "no ground" teleports while
     * climbing, repro docs/autoplay/repro_p2_unstick_climbing.jsonl] */
    if (!g_us_t0 || (x - g_us_x) * (x - g_us_x) + (y - g_us_y) * (y - g_us_y) + (zz - g_us_z) * (zz - g_us_z) > 50.0f * 50.0f) {
        g_us_t0 = now; g_us_last = now; g_us_x = x; g_us_y = y; g_us_z = zz; return;
    }
    g_us_last = now;
    /* 4 s let the harness's straight walk into a wall teleport P2 [measured: runs/coopui_000858]. The half
     * time with no ground object (+0x390) meant for the body in the ground also caught P2 hanging on a wall
     * with the stick pushed (no ground either): one time for all now */
    const int grounded = rd32(cl + 0x390) != 0;
    if (now - g_us_t0 < (uint32_t)g_unstick_ms) return;
    const float z = rdpos(cl, 2);
    const uint32_t held = now - g_us_t0;
    place_clone(c, hero, cl, 250.0f);
    g_us_t0 = 0;
    if (g_unsticks++ < 16)
        fprintf(stderr, "[coop] P2 stuck: stick %.2f,%.2f for %u ms at (%.0f,%.0f,%.0f) without moving (%s) | clone +2B4 0x%08X pad1 focus 0x%08X slot4 0x%08X -> beside P1 at (%.0f,%.0f,%.0f)\n",
                sx, sy, held, x, y, z, grounded ? "on ground" : "no ground", rd32(cl + 0x2B4), rd32(PAD1 + 0x600), pad_slot(1, 4), rdpos(cl, 0), rdpos(cl, 1), rdpos(cl, 2));
}
static void clone_wake_if_moving(ppu_context* c, uint32_t cl)
{
    uint32_t pad = rd32(cl + 0x2B4);
    if (!pad || !ok(pad, 0x10)) return;
    float sx = rdf(pad + 4), sy = rdf(pad + 8);
    if (sx * sx + sy * sy < 0.01f || rd32(cl + 0xA8) == 1u) return;
    ppu_context saved = *c;
    c->gpr[3] = cl; c->gpr[4] = 1;
    coop_call_wake(c);
    *c = saved;
    g_wakes++;
}

static int g_net_on; static int g_pin_save;
static uint64_t g_tick_ns_sum, g_tick_n; static uint32_t g_stat_ms;
/* the local hero's state for the other side, once per frame */
static void publish_local(uint32_t hero)
{
    if (!g_net_on) return;
    if (coop_netplay_on()) { coop_netplay_publish(hero); return; }
    static float px, py, pz; static uint32_t pt; static float vx, vy, vz;
    uint32_t now = ms_now_c();
    float x = rdpos(hero, 0), y = rdpos(hero, 1), z = rdpos(hero, 2);
    if (pt && now - pt >= 50u) { float dt = (float)(now - pt) / 1000.0f; vx = (x - px) / dt; vy = (y - py) / dt; vz = (z - pz) / dt; px = x; py = y; pz = z; pt = now; }
    else if (!pt) { px = x; py = y; pz = z; pt = now; }
    coop_state s; memset(&s, 0, sizeof s);
    s.x = x; s.y = y; s.z = z; s.vx = vx; s.vy = vy; s.vz = vz;
    s.heading = atan2f(vy, vx);
    float sx = rdf(PAD0 + 4), sy = rdf(PAD0 + 8);
    s.stick_x = (int8_t)(sx * 127.0f); s.stick_y = (int8_t)(sy * 127.0f);
    coop_net_publish(&s);
}

/* PS3RECOMP_COOP_P2_FILE=<path>: a scripted pad on port 1 for tests, the PS3_PAD_FILE format (button
 * names held while in the file, LX=/LY=/RX=/RY= 0-255). Fed through the remote port, so it wins
 * over a real second controller while set. */
extern void cellPad_remote_set(int port, uint16_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry, uint32_t now_ms);
static void p2_file_feed(void)
{
    static const char* path = (const char*)-1;
    if (path == (const char*)-1) path = getenv("PS3RECOMP_COOP_P2_FILE");
    if (!path) return;
    static const struct { const char* n; uint16_t b; } map[] = {
        {"SELECT", 0x0001}, {"L3", 0x0002}, {"R3", 0x0004}, {"START", 0x0008}, {"UP", 0x0010}, {"RIGHT", 0x0020},
        {"DOWN", 0x0040}, {"LEFT", 0x0080}, {"L2", 0x0100}, {"R2", 0x0200}, {"L1", 0x0400}, {"R1", 0x0800},
        {"TRIANGLE", 0x1000}, {"CIRCLE", 0x2000}, {"CROSS", 0x4000}, {"SQUARE", 0x8000},
    };
    char buf[512]; size_t n = 0;
    FILE* f = fopen(path, "r");
    if (f) { n = fread(buf, 1, sizeof buf - 1, f); fclose(f); }
    buf[n] = 0;
    uint16_t b = 0; int a[4] = { 128, 128, 128, 128 };
    char* save = NULL;
    for (char* t = strtok_r(buf, " \t\r\n,", &save); t; t = strtok_r(NULL, " \t\r\n,", &save)) {
        if (t[0] && t[1] == 'X' && t[2] == '=' && (t[0] == 'L' || t[0] == 'R')) { a[t[0] == 'R' ? 2 : 0] = atoi(t + 3); continue; }
        if (t[0] && t[1] == 'Y' && t[2] == '=' && (t[0] == 'L' || t[0] == 'R')) { a[t[0] == 'R' ? 3 : 1] = atoi(t + 3); continue; }
        for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++) if (!strcmp(t, map[i].n)) b |= map[i].b;
    }
    static uint16_t last = 0xFFFF;
    if (b != last) { fprintf(stderr, "[coop] P2 file pad: buttons 0x%04X\n", b); last = b; }
    for (int i = 0; i < 4; i++) a[i] = a[i] < 0 ? 0 : a[i] > 255 ? 255 : a[i];
    cellPad_remote_set(1, b, (uint8_t)a[0], (uint8_t)a[1], (uint8_t)a[2], (uint8_t)a[3], ms_now_c());
}

/* the waits before P2 spawns and before its skills, pad and view: the player's defaults; the env values are
 * for tests (docs/TESTING.md) */
static uint32_t g_spawn_delay_ms = 30000u, g_skills_delay_ms = 5000u;
static int puppet_tick(ppu_context* c)
{
    if (t_in_puppet) return 0;
    p2_file_feed();
    uint32_t hero = g_hero;
    if (!hero || coop_tid() != g_game_tid) return 0;   /* one thread only: set_pos races the world update otherwise */
    coop_skins_tick(c, hero, ms_now_c() - g_hero_ms);   /* the F1 menu's Skins page */
    if (g_clone_mode) { t_in_puppet = 1; coop_ally_tick(c, hero, g_puppet_ref); t_in_puppet = 0; }   /* the ally body (ALLIES.md 10); before the teardown frees the clone */
    if (g_td_v2 || g_td_c2) { t_in_puppet = 1; coop_teardown(c); t_in_puppet = 0; }
    menu2_tick(c);
    if (!g_puppet_on) return 0;
    /* the hero is built while the save still loads; set_pos on an NPC the world has not
     * taken yet hangs the game. Wait until the world has been running a while. */
    if (ms_now_c() - g_hero_ms < g_spawn_delay_ms) return 0;   /* 30 s; PS3RECOMP_COOP_SPAWN_DELAY_MS for tests (docs/TESTING.md) */
    static int first = 1;
    if (first) { first = 0; fprintf(stderr, "[coop] get_pos(hero) hook live\n"); }
    if (g_skills_log_ms && ms_now_c() - g_skills_log_ms > g_skills_delay_ms) { g_skills_log_ms = 0; if (g_skills_mode) { give_clone_skills(c, hero, g_puppet); if (g_mode == 1 || coop_netplay_on()) claim_pad1(c, g_puppet); if (g_view2_on && !g_view2_done) { if (g_mode == 1) { t_in_puppet = 1; view2_setup(c, hero, g_puppet); t_in_puppet = 0; } else { g_view2_done = 1; fprintf(stderr, "[coop] view2: needs PS3RECOMP_COOP_MODE=stream: skip\n"); } } g_skills_log_ms = ms_now_c() - 3000u; g_skills_mode = 0; } log_skills(hero, g_puppet); }
    if (g_puppet && g_puppet_ref && (g_skills_log_ms == 0)) clone_wake_if_moving(c, g_puppet);
    if (g_v2) view2_log(g_puppet_ref);
    if (rd32(hero + 0x390)) { g_p1_ground_pos[0] = rdpos(hero, 0); g_p1_ground_pos[1] = rdpos(hero, 1); g_p1_ground_pos[2] = rdpos(hero, 2); g_p1_ground_have = 1; }
    if (g_puppet_ref && g_clone_mode) { clone_down_tick(c, hero, g_puppet_ref); clone_unstick_tick(c, hero, g_puppet_ref); }
    if (g_puppet_ref) hurt_test_tick(c, hero, g_puppet_ref);
    uint64_t t0_ = now_ns();
    coop_state rs; memset(&rs, 0, sizeof rs);
    int have = g_net_on && coop_net_remote(&rs, coop_net_now_ms());
    g_recv_on = have;
    publish_local(hero);
    if (g_net_on && coop_netplay_on() && g_puppet_ref) { t_in_puppet = 1; coop_netplay_tick(c, hero, g_puppet_ref); t_in_puppet = 0; }
    if (g_shadow_ok && g_puppet) { if (g_pin_save) vm_base[0xA008A1u] = 1; clone_motion(hero, &rs, have, g_puppet); }   /* PS3RECOMP_COOP_PINSAVE=1: saves stay off while a clone exists */      /* every frame: the stick the clone runs on */
    g_tick_ns_sum += now_ns() - t0_; g_tick_n++;
    if (ms_now_c() - g_stat_ms >= 2000u) {
        g_stat_ms = ms_now_c();
        coop_net_stat_t st; memset(&st, 0, sizeof st); if (g_net_on) coop_net_stats(&st);
        float cx = g_puppet ? rdpos(g_puppet, 0) : 0, cy = g_puppet ? rdpos(g_puppet, 1) : 0;
        float ex = have ? rs.x - cx : 0, ey = have ? rs.y - cy : 0;
        fprintf(stderr, "[coop stats] tick %.1f us avg | net sent %llu recv %llu lost %llu ooo %llu rtt %d age %u | remote %s (%.0f,%.0f v=%.0f,%.0f) clone (%.0f,%.0f) err %.0f | shadow stick %.2f,%.2f\n",
                g_tick_n ? (double)g_tick_ns_sum / g_tick_n / 1000.0 : 0.0, (unsigned long long)st.sent, (unsigned long long)st.received, (unsigned long long)st.lost,
                (unsigned long long)st.out_of_order, (int)st.rtt_ms, (unsigned)st.last_rx_age_ms, have ? "yes" : "no", rs.x, rs.y, rs.vx, rs.vy, cx, cy, sqrtf(ex * ex + ey * ey),
                g_shadow_ok ? rdf(SHADOW_PAD + 4) : 0.0f, g_shadow_ok ? rdf(SHADOW_PAD + 8) : 0.0f);
        /* +2B4 = the pad the clone's hero reads (0x00A05F60 pad 1; 0x00A065F0 = the null pad: something else
         * holds pad 1's focus, named by "focus") */
        fprintf(stderr, "[coop ticks/2s] hero1 vf83 %u mgr %u A8=%u | clone vf83 %u mgr %u A8=%u wakes %u pad1 %.2f,%.2f | clone +2B4 0x%08X pad1 focus 0x%08X slot4 0x%08X\n", g_tk[0], g_tk[2], g_hero ? rd32(g_hero + 0xA8) : 0, g_tk[1], g_tk[3], g_puppet ? rd32(g_puppet + 0xA8) : 0, g_wakes, rdf(0xA05F60 + 4), rdf(0xA05F60 + 8),
                g_puppet_ref && ok(g_puppet_ref, 0x2B8) ? rd32(g_puppet_ref + 0x2B4) : 0, rd32(PAD1 + 0x600), pad_slot(1, 4)); g_tk[0] = g_tk[1] = g_tk[2] = g_tk[3] = 0;
        g_tick_ns_sum = 0; g_tick_n = 0;
    }
    uint64_t t = now_ns();
    if (t - g_last_ns < g_puppet_gap_ns) return 0;
    g_last_ns = t;
    if (!g_puppet) {
        if (g_clone_mode && !coop_ally_ready(c, hero)) return 0;   /* the ally's character pack still loading */
        if (g_clone_mode) { g_puppet = g_site_mode ? make_site_clone(c, hero) : 0; if (!g_puppet) g_puppet = make_clone(c, hero); }
        else g_puppet = pick_puppet(hero);
        if (g_clone_mode && !g_puppet) g_puppet_on = 0;   /* one try */
        if (g_puppet && g_clone_mode) {
            g_puppet_ref = g_puppet; if (g_mode != 1 && !coop_netplay_on()) make_shadow_pad(g_puppet);
            /* the site spawn leaves the clone at the level's hero spawn point, often under the
             * ground here: left alone (net mode had no leash) it fell, died, and a dying CHero
             * restarts the world for both players. Put it beside the hero at once. */
            place_clone(c, hero, g_puppet, 250.0f);
            fprintf(stderr, "[coop] clone placed beside the hero at spawn -> z %.0f ground 0x%08X\n", rdpos(g_puppet, 2), rd32(g_puppet + 0x390));
            log_skills(hero, g_puppet); g_skills_log_ms = ms_now_c();
        }
        /* was "puppet = NPC" for both paths: STABILITY.md item 3 read the clone's spawn line as an NPC
         * puppet. The 12/11 16:53 crash right after it is SITE_SPAWN_CRASH.md (the pair list overflow),
         * guarded by on_pair_push since c15661d: "pair list count 4 ... dropped N" in every site spawn */
        if (g_puppet) fprintf(stderr, "[coop] puppet = %s 0x%08X vt=0x%08X\n", g_clone_mode ? "clone (hero 2)" : "NPC (PS3RECOMP_COOP_CLONE unset)", g_puppet, rd32(g_puppet));
        return 0;
    }
    if (rd32(g_puppet) < 0x800000 || rd32(g_puppet) > 0x940000) {
        if (g_clone_mode && g_puppet_ref) {
            /* BUG_HUNT.md H5: the clone object is gone in a world that goes on. Spawning another here gave
             * a second clone with no thaw, no pad and no view; end co-op for this world instead. */
            fprintf(stderr, "[coop] clone 0x%08X lost its vtable (0x%08X) in a running world: co-op off until the next world\n", g_puppet, rd32(g_puppet));
            clone_forget("clone lost");
            g_puppet_on = 0;
        } else g_puppet = 0;
        return 0;
    }
    if (g_mode == 1) { stream_leash(c, hero, g_puppet); return 0; }
    if (coop_netplay_on()) {   /* net M1: coop_netplay_tick follows and snaps, every tick */
        /* until the link drives it, and whenever it falls under the map, keep it beside the hero */
        float dz = rdpos(g_puppet, 2) - rdpos(hero, 2);
        if (dz < -800.0f && rd32(g_puppet + 0x390) == 0) {
            place_clone(c, hero, g_puppet, 250.0f);
            fprintf(stderr, "[coop net] clone fell %.0f cm below the hero with no ground: put back beside the hero\n", -dz);
        }
        return 0;
    }
    /* The thread's own context, saved and put back: a copy is a second "thread" to the
     * atomics layer (reservations, SPU coherence marks) and left the main loop spinning. */
    ppu_context saved = *c;
    ppu_context* tp = c;
    tp->gpr[3] = g_puppet;
    float p[4];
    if (g_recv_on) {
        p[0] = rs.x; p[1] = rs.y; p[2] = rs.z; p[3] = 1.0f;
        /* Two characters in the same spot are two colliders inside each other: the
         * solver hung the game. Keep the puppet at least 2 m from the local hero. */
        float dx = p[0] - rdpos(hero, 0), dy = p[1] - rdpos(hero, 1);
        if (!g_clone_mode && dx * dx + dy * dy < 200.0f * 200.0f) { p[0] = rdpos(hero, 0) + 200.0f; p[1] = rdpos(hero, 1); }
    } else {
        p[0] = rdpos(hero, 0) + 400.0f; p[1] = rdpos(hero, 1); p[2] = rdpos(hero, 2); p[3] = 1.0f;
        if (g_mirror && g_shadow_ok) {      /* it runs beside me on my own input; pull it back only when it strays */
            float ex = p[0] - rdpos(g_puppet, 0), ey = p[1] - rdpos(g_puppet, 1);
            if (ex * ex + ey * ey < 800.0f * 800.0f && rdpos(g_puppet, 0) != 0.0f) { *c = saved; return 0; }
        }
    }
    if (g_clone_mode && g_shadow_ok && g_recv_on) {
        /* the clone runs on its own (shadow pad); only pull it back when it has drifted */
        float ex = p[0] - rdpos(g_puppet, 0), ey = p[1] - rdpos(g_puppet, 1);
        if (ex * ex + ey * ey < 800.0f * 800.0f) { *c = saved; return 0; }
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
    /* The hero's matrix rows twice a second: 12 lines a second, a third of a split play log.
     * PS3RECOMP_COOP_HERO_DUMP=1 brings them back. */
    { const char* d = getenv("PS3RECOMP_COOP_HERO_DUMP"); if (!(d && d[0] == '1')) return NULL; }
    for (;;) {
        coop_sleep_us(500000);
        if (!vm_base) continue;
        uint32_t h = g_hero;
        if (h && ok(h, 0x2BC0)) { fprintf(stderr, "[coop] hero 0x%08X\n", h); dump_vecs("hero", h, 0x80, 0xD0); }
    }
    return NULL;
}

/* PS3RECOMP_COOP_P1_SKIN without the co-op observers: the hero's constructor tells us who the hero is and the
 * game's per-frame tick (the one puppet_tick takes) asks for the skin once the world has run a few seconds. No
 * clone, no second player: the skin menu of the start screen and its preview job use this. */
static int g_solo_skin_done;
static int solo_skin_tick(ppu_context* c)
{
    const uint32_t hero = g_hero;
    static uint32_t last_hero;
    if (!hero) return 0;
    if (hero != last_hero) { last_hero = hero; g_game_tid = coop_tid(); }   /* the thread that ticks it, not the one that built it */
    if (coop_tid() != g_game_tid) return 0;
    if (ms_now_c() - g_hero_ms < 3000u) return 0;           /* the world is still building */
    coop_skins_tick(c, hero, ms_now_c() - g_hero_ms);       /* the F1 menu's Skins page */
    if (g_solo_skin_done || ms_now_c() - g_hero_ms < 8000u) return 0;
    if (coop_ally_solo_skin(c, hero)) g_solo_skin_done = 1;   /* 0: the world reloads; the new hero starts the wait again */
    return 0;
}

/* Registered before main, like the other native entries: the table is read
 * when the first guest function runs. */
__attribute__((constructor)) static void coop_register(void)
{
    { const char* sk = getenv("PS3RECOMP_COOP_P1_SKIN"); const char* pr = getenv("PS3RECOMP_COOP_PROBE"); const char* md = getenv("PS3RECOMP_COOP_MODE");
      if (!(pr && pr[0] == '1') && !(md && md[0])) {
          if (sk && sk[0]) fprintf(stderr, "[coop skin] solo: the game's skin change for P1 (PS3RECOMP_COOP_P1_SKIN=%s)\n", sk);
          ppu_native_register(0x0014E914u, on_hero_ctor);
          ppu_native_register(0x000DF64Cu, solo_skin_tick);
          return;
      } }
    { const char* m = getenv("PS3RECOMP_COOP_MODE");
      if (m && !strcmp(m, "stream")) { g_mode = 1; coop_setenv("PS3RECOMP_COOP_PROBE", "1"); coop_setenv("PS3RECOMP_COOP_PUPPET", "1"); coop_setenv("PS3RECOMP_COOP_CLONE", "1"); coop_setenv("PS3RECOMP_COOP_SKILLS", "1"); }
      else if (m && !strcmp(m, "net")) { g_mode = 2; coop_setenv("PS3RECOMP_COOP_PROBE", "1"); coop_setenv("PS3RECOMP_COOP_PUPPET", "1"); coop_setenv("PS3RECOMP_COOP_CLONE", "1"); coop_setenv("PS3RECOMP_COOP_SKILLS", "1"); } }
    const char* e = getenv("PS3RECOMP_COOP_PROBE");
    if (!e || e[0] != '1') return;
    fprintf(stderr, "[coop] observers registered\n");
    ppu_native_register(0x0014E914u, on_hero_ctor);
    ppu_native_register(0x00290054u, on_claim_pad);
    ppu_native_register(0x001B023Cu, on_owned_by);
    ppu_native_register(0x004C223Cu, on_get_hero);
    { const char* bl = getenv("PS3RECOMP_COOP_BLEED"); if (bl && bl[0] == '1') {
        ppu_native_register(0x004DCB90u, obs_gun_call); ppu_native_register(0x004DCB4Cu, obs_gun_call);
        ppu_native_register(0x004DCB28u, obs_gun_call); ppu_native_register(0x004E3B8Cu, obs_fx);
        ppu_native_register(0x004566C0u, obs_fx);       g_bleed_on = 1; } }   /* the damage line: on_hero_damage */
    /* BUG_HUNT.md H1: P2 goes down and comes back beside P1 instead of dying the hero's death */
    { const char* rs = getenv("PS3RECOMP_COOP_RESPAWN_MS"); if (rs && atoi(rs) >= 0) g_respawn_ms = atoi(rs); }
    { const char* us = getenv("PS3RECOMP_COOP_UNSTICK_MS"); if (us) g_unstick_ms = atoi(us); }
    { const char* pb = getenv("PS3RECOMP_COOP_TEST_PUTBACK"); if (pb && *pb && *pb != '0') { g_pbt = !strcmp(pb, "old") ? 2 : 1; fprintf(stderr, "[coop] putback test: on (%s rule): put-backs asked while P1 is in the air\n", g_pbt == 2 ? "old" : "current"); } }
    { const char* sd = getenv("PS3RECOMP_COOP_SPAWN_DELAY_MS"); if (sd && atoi(sd) >= 0) { g_spawn_delay_ms = (uint32_t)atoi(sd); fprintf(stderr, "[coop] test: P2 spawns %u ms after the hero (PS3RECOMP_COOP_SPAWN_DELAY_MS)\n", g_spawn_delay_ms); } }
    { const char* kd = getenv("PS3RECOMP_COOP_SKILLS_DELAY_MS"); if (kd && atoi(kd) >= 0) { g_skills_delay_ms = (uint32_t)atoi(kd); fprintf(stderr, "[coop] test: P2's skills/pad/view %u ms after the spawn (PS3RECOMP_COOP_SKILLS_DELAY_MS)\n", g_skills_delay_ms); } }
    { const char* ph = getenv("PS3RECOMP_COOP_PAUSE_HERO"); g_pause_hero_p1 = ph && !strcmp(ph, "p1"); }
    { const char* ps = getenv("PS3RECOMP_COOP_PAD_SELECT"); if (ps) g_pad_select = (uint32_t)strtoul(ps, NULL, 0); }
    ppu_native_register(0x0014BB94u, on_hero_damage);
    ppu_native_register(0x0016D36Cu, on_gun_state);
    ppu_native_register(0x003454E8u, on_die_immediate);
    ppu_native_register(0x00101A88u, on_pair_push);
    ppu_native_register(0x0022A174u, on_bar5);
    ppu_native_register(0x00228A68u, on_bar8);
    ppu_native_register(0x00221DC0u, on_pole5);
    ppu_native_register(0x002218E0u, on_pole6);
    ppu_native_register(0x002218D8u, on_poleh);
    { const char* si = getenv("PS3RECOMP_COOP_SITE"); if (si && si[0] == '0') g_site_mode = 0; }
    { const char* in = getenv("PS3RECOMP_COOP_INIT"); if (in && in[0] == '0') g_script_init = 0; }
    { const char* v2 = getenv("PS3RECOMP_COOP_VIEW2"); g_view2_on = v2 && v2[0] == '1'; if (g_view2_on) fprintf(stderr, "[coop] view2: E1 on (second CView + camera on pad 1, out of the render list)\n"); }
    { const char* rm = getenv("PS3RECOMP_COOP_REMOTE");
      if (rm && !strcmp(rm, "host")) {
          g_remote_on = 1;
          if (!g_view2_on) { g_view2_on = 1; fprintf(stderr, "[coop] view2: E1 on for the online co-op stream (PS3RECOMP_COOP_REMOTE=host)\n"); }
      } }
    { const char* sp = getenv("PS3RECOMP_COOP_SPLIT");
      if (sp && sp[0] == '1') {
          if (!g_view2_on) fprintf(stderr, "[coop] split: needs PS3RECOMP_COOP_VIEW2=1: off\n");
          else {
              const char* lg = getenv("PS3RECOMP_COOP_SPLIT_LAG");
              g_split_lag = lg ? atoi(lg) : 0;
              if (g_split_lag < 0 || g_split_lag > 3) g_split_lag = 0;
              g_split_on = 1;
              /* each player has a camera now: the stream leash only keeps P2 inside what is loaded */
              if (!getenv("PS3RECOMP_COOP_LEASH")) g_leash = 8000.0f;
              /* off by default since 12/11/2026: split verified, and the probe is a check per ec5f job on every SPU */
              { const char* pr = getenv("PS3RECOMP_COOP_SPLIT_PROBE"); g_coop_split_probe = pr && pr[0] == '1'; }
              ppu_native_register(0x002D07CCu, on_render_driver);
              fprintf(stderr, "[coop] split: M2 on (A-alt, top P1 / bottom P2, flip tag lag %d, leash %.0f cm); waits for view2\n", g_split_lag, g_leash);
          }
      } }
    if (g_remote_on && !g_split_on) {
        if (!getenv("PS3RECOMP_COOP_LEASH")) g_leash = 8000.0f;   /* P2 has its own camera */
        ppu_native_register(0x002D07CCu, on_render_driver);
        fprintf(stderr, "[coop] remote: P2's view alternates with P1's while a friend receives the stream (leash %.0f cm)\n", g_leash);
    }
    if (g_split_on || g_remote_on) {   /* SPLIT_UI.md 16: the screen fills per view */
        const char* fl = getenv("PS3RECOMP_COOP_FILL2"); g_fill2_on = !(fl && fl[0] == '0');
        if (g_fill2_on) ppu_native_register(0x00105E30u, on_fill_blend);
        fprintf(stderr, "[coop] fill2: screen fills (damage tint, blur, desaturation) %s\n", g_fill2_on ? "only in the view of the player they belong to" : "off: in both views");
    }
    { const char* hf = getenv("PS3RECOMP_COOP_TEST_HURT"); if (hf && hf[0]) { g_hurt_file = hf; fprintf(stderr, "[coop] test: PS3RECOMP_COOP_TEST_HURT=%s\n", hf); } }
    /* docs/coop/SPLIT_MENU.md + SPLIT_UI.md: the menus per player; on by default whenever P2 has its own
     * view (split screen or the online stream). Online without it, the friend's power menu slowed
     * the whole world and listened to pad 0 only, so the friend could neither steer nor close it. */
    for (int s = 0; s < 19; s++) g_clk_other[s] = 1.0f;
    { const char* m2 = getenv("PS3RECOMP_COOP_MENU2");
      g_m2_on = m2 ? m2[0] == '1' : (g_split_on || g_remote_on);
      if (g_m2_on && !g_split_on && !g_remote_on) fprintf(stderr, "[coop] menu2: without PS3RECOMP_COOP_SPLIT=1 the menu has no half to keep to; owner, pad, clock and loadout still apply\n");
      if (g_m2_on) {
          const char* lo = getenv("PS3RECOMP_COOP_MENU2_LOADOUT"); g_m2_loadout_on = !(lo && lo[0] == '0');
          const char* hd = getenv("PS3RECOMP_COOP_MENU2_HIDE");    g_m2_hide_on = !(hd && hd[0] == '0');
          const char* sm = getenv("PS3RECOMP_COOP_MENU2_SLOTS");   if (sm) g_m2_slot_mask = (uint32_t)strtoul(sm, NULL, 0) & 0x7FFFFu;
          const char* pz = getenv("PS3RECOMP_COOP_PAUSE");         g_pause2_on = !(pz && !strcmp(pz, "global"));
          ppu_native_register(0x001768B8u, on_gun_tick);
          if (g_m2_loadout_on) {   /* P2_POWERS.md: P2's power set rides on P2's loadout */
              const char* pw = getenv("PS3RECOMP_COOP_P2_POWERS"); const char* ch = getenv("PS3RECOMP_COOP_P2_CHAR");
              if (!pw || !pw[0] || !strcasecmp(pw, "auto")) g_p2pow = ch && !strncasecmp(ch, "kuo", 3) ? 1 : ch && !strncasecmp(ch, "nix", 3) ? 2 : 0;
              else g_p2pow = !strcasecmp(pw, "ice") ? 1 : !strcasecmp(pw, "fire") ? 2 : 0;
              if (pw && pw[0] && strcasecmp(pw, "auto") && strcasecmp(pw, "ice") && strcasecmp(pw, "fire") && strcasecmp(pw, "cole"))
                  fprintf(stderr, "[coop] p2powers: PS3RECOMP_COOP_P2_POWERS=%s unknown (auto, cole, ice, fire): P1's set\n", pw);
              const int r = ppu_native_register(0x0012591Cu, on_save_serialize);
              { const char* tr = getenv("PS3RECOMP_COOP_P2POW_TRACE"); g_pt_on = tr && tr[0] == '1'; }
              if (g_p2pow || g_pt_on) ppu_native_register(0x00125074u, on_pow_side);
              { const char* tr = getenv("PS3RECOMP_COOP_P2POW_TRACE"); if (tr && tr[0] == '1') { g_pt_on = 1;
                  const int e = ppu_native_register(0x00124B38u, on_pt_flags)
                              | ppu_native_register(0x00128C74u, on_pt_slot1) | ppu_native_register(0x00055EF8u, on_pt_slotlist);
                  int nt = 0; ppu_native_table(&nt);
                  fprintf(stderr, "[coop] test: PS3RECOMP_COOP_P2POW_TRACE=1%s (native hooks %d)\n", e ? " NOT all registered (table full)" : "", nt); } }
              { const char* ts = getenv("PS3RECOMP_COOP_TEST_SAVE"); if (ts && ts[0] == '1') { g_test_save = 1; fprintf(stderr, "[coop] test: PS3RECOMP_COOP_TEST_SAVE=1\n"); } }
              fprintf(stderr, "[coop] p2powers: %s (%s%s%s)%s\n", g_p2pow == 1 ? "ice: Kuo's package on for P2, the fire side off" : g_p2pow == 2 ? "fire: Nix's package on for P2, the ice side off" : "P1's set",
                      pw && pw[0] ? pw : "auto", ch && ch[0] ? ", p2_char " : "", ch && ch[0] ? ch : "", r ? " | save guard NOT registered" : " | save guard on");
          } else if (getenv("PS3RECOMP_COOP_P2_POWERS")) fprintf(stderr, "[coop] p2powers: needs the per-player loadout (PS3RECOMP_COOP_MENU2_LOADOUT=0 turns it off): P1's set\n");
          ppu_native_register(0x001BADB8u, on_menu_open);
          ppu_native_register(0x00084A90u, on_clock_slot);
          ppu_native_register(0x002C4A20u, on_radial_open);
          ppu_native_register(0x001BA9D8u, on_cmenu_activate);
          ppu_native_register(0x001BABD0u, on_cmenu_deactivate);
          ppu_native_register(0x001BAE80u, on_cmenu_deact78);
          ppu_native_register(0x0028A380u, on_ping_measure);
          if (g_split_on || g_remote_on) {        /* the ping's glow only in the pulser's view */
              const char* gm = getenv("PS3RECOMP_COOP_PING_GLOW_MS"); if (gm) g_glow_ms = (uint32_t)atoi(gm);
              if (g_glow_ms) { ppu_native_register(0x000F1934u, on_ping_light); ppu_native_register(0x002A5BBCu, on_ps_draw); ppu_native_register(0x002B91F4u, on_lightning_draw); }
          }
          ppu_native_register(0x00254ACCu, on_relax);
          ppu_native_register(0x002D2150u, on_rumble);
          if (g_pause2_on) ppu_native_register(0x00189F74u, on_pad_start);
          fprintf(stderr, "[coop] menu2: on (power menus 690/691%s per player: owner's pad, the owner's menu clock writes get the game's value (slots 0x%05X), own loadout %s, skipped in the other view %s)\n",
                  g_pause2_on ? ", pause 688 and what they open" : "", g_m2_slot_mask, g_m2_loadout_on ? "on" : "off", g_m2_hide_on ? "on" : "off");
          fprintf(stderr, "[coop] menu2: pause %s\n", g_pause2_on
                  ? "split: START opens the pause menu in the presser's view only and the world goes on; both players in a pausing menu pause the world (PS3RECOMP_COOP_PAUSE=global for the classic pause)"
                  : "global (PS3RECOMP_COOP_PAUSE=global): the pause menu pauses the world for both and shows in both views");
      } }
    /* SPLIT_UI.md: each player's HUD in their own view (the clone's container brought a second HUD) */
    { const char* h2 = getenv("PS3RECOMP_COOP_HUD2");
      const char* pp = getenv("PS3RECOMP_COOP_PUPPET"); const char* cl = getenv("PS3RECOMP_COOP_CLONE");
      g_hud2_on = h2 ? h2[0] == '1' : (pp && pp[0] == '1' && cl && cl[0] == '1');
      if (g_hud2_on) {
          ppu_native_register(0x0042A090u, on_meter_damage);
          ppu_native_register(0x004299ECu, on_meter_magic);
          ppu_native_register(0x00429CDCu, on_meter_combo);
          fprintf(stderr, "[coop] hud2: on (P2's HUD only in P2's view, hero 1's out of it where P2 has its own; %s)\n",
                  g_split_on || g_remote_on ? "two views" : "one view: P2's copy not drawn");
      } }
    if (g_m2_on || g_hud2_on) ppu_native_register(0x00426A70u, on_uno_draw);
    ppu_native_register(0x001E0900u, on_npc_ctor);
    ppu_native_register(0x006BCEE4u, on_hero_create);
    ppu_native_register(0x000AA718u, on_create_by_id);
    ppu_native_register(0x00162D38u, on_power_sync);
    ppu_native_register(0x14D968u, on_tick_hero); ppu_native_register(0x2FC3BCu, on_tick_mgr);
    ppu_native_register(0x4DB65Cu, on_so1); ppu_native_register(0x4DB6A4u, on_so2); ppu_native_register(0x3421F8u, on_so3); ppu_native_register(0x34200Cu, on_so4); ppu_native_register(0x2F4B5Cu, on_so5);
    { const char* p = getenv("PS3RECOMP_COOP_PUPPET"); if (p && p[0] == '1') { g_puppet_on = 1; g_puppet_cfg = 1; { const char* cl = getenv("PS3RECOMP_COOP_CLONE"); g_clone_mode = cl && cl[0] == '1'; } { const char* le = getenv("PS3RECOMP_COOP_LEASH"); if (le && atof(le) > 100.0) g_leash = (float)atof(le); } { const char* ps = getenv("PS3RECOMP_COOP_PINSAVE"); g_pin_save = ps && ps[0] == '1'; } { const char* mi = getenv("PS3RECOMP_COOP_MIRROR"); g_mirror = mi && mi[0] == '1'; } { const char* sk = getenv("PS3RECOMP_COOP_SKILLS"); g_skills_mode = sk && sk[0] == '1'; g_skills_cfg = g_skills_mode; } { const char* fl = getenv("PS3RECOMP_COOP_STICK_FLIP"); if (fl && atoi(fl) < 0) g_stick_flip = -1.0f; } { const char* y = getenv("PS3RECOMP_COOP_YAW_DEG"); if (y) g_yaw_off = (float)atof(y) * 3.14159265f / 180.0f; } { const char* g = getenv("PS3RECOMP_COOP_GAP_MS"); if (g && atoi(g) > 0) g_puppet_gap_ns = (uint64_t)atoi(g) * 1000000ull; } ppu_native_register(0x000DF64Cu, puppet_tick); } }
}

void coop_start(void)
{
    const char* e = getenv("PS3RECOMP_COOP_PROBE");
    if (!e || e[0] != '1') return;
    pthread_t nt;
    { const char* s = getenv("PS3RECOMP_COOP_SEND"); const char* r = getenv("PS3RECOMP_COOP_RECV");
      if ((s && *s) || (r && *r)) { g_net_on = coop_net_start(s && *s ? s : NULL, r && *r ? atoi(r) : 0) == 0; fprintf(stderr, "[coop] network layer %s\n", g_net_on ? "on" : "FAILED"); } }
    (void)nt;
    pthread_t t;
    if (pthread_create(&t, NULL, probe, NULL) == 0) pthread_detach(t);
}
