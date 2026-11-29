/* coop_ally.c - see coop_ally.h and docs/coop/ALLIES.md. C gnu11.
 *
 * Guest addresses below are measured on BCUS98125 01.00 (ALLIES.md tags each one). */
#include "coop_ally.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <math.h>

#include "ppu_context.h"

extern uint8_t* vm_base;
extern int coop_call_addr(ppu_context*, uint32_t addr);

/* ---- pure ---- */

/* Character symbols: the {id, name} table at 0x8D2868 in the EBOOT; the char manager's
 * catalog (0x9BF8B0+0x334) is keyed by them and a character pack registers its proxy
 * file under the same id (ALLIES.md 2.2-2.3). */
static const coop_ally_def k_allies[] = {
    { "zeke",         "zeke_militia", 0x789u },   /* Zeke as in New Marais */
    { "zeke_militia", "zeke_militia", 0x789u },
    { "zeke_classic", "zeke",         0x788u },   /* the Empire City prologue's Zeke (install1) */
    { "kuo",          "kuo_conduit",  0x78Eu },   /* Kuo after the transfusion */
    { "kuo_conduit",  "kuo_conduit",  0x78Eu },
    { "kuo_fbi",      "kuo_fbi",      0x78Du },
    { "kuo_prisoner", "kuo_prisoner", 0x78Fu },
    { "nix",          "nix",          0x78Au },
    { "nix_militia",  "nix_militia",  0x78Cu },
    /* the rest of the character table (0x8D2868, {name, id}: ALLIES.md 11.3); names lower-case + '_',
     * under 24 chars (settings.cpp p2_char) */
    { "bertrand",        "bertrand",                     0x798u },
    { "laroche",         "laroche",                      0x799u },
    { "sara",            "sara",                         0x7A0u },
    { "john",            "john",                         0x7A1u },
    { "wolfe",           "wolfe",                        0x7A2u },
    { "police",          "police",                       0x790u },
    { "militia",         "first_thug",                   0x764u },
    { "militia_heavy",   "militia_heavy",                0x76Fu },
    { "shotgun_militia", "Shotgun_Militia",              0x772u },
    { "ice_soldier",     "ice_soldier",                  0x774u },
    { "ice_heavy",       "ice_heavy",                    0x77Du },
    { "ice_elite",       "ice_elite",                    0x785u },
    { "ice_golem",       "ice_golem",                    0x784u },
    { "swamp_monster",   "swamp_monster_melee",          0x793u },
    { "swamp_bomber",    "swamp_monster_suicide_bomber", 0x796u },
    { "plant_elite",     "plant_elite",                  0x781u },
    { "plant_giant",     "plant_giant",                  0x780u },
    { "beast",           "beast",                        0x79Fu },
};

const coop_ally_def* coop_ally_lookup(const char* name)
{
    if (!name || !name[0] || !strcasecmp(name, "cole")) return NULL;
    for (size_t i = 0; i < sizeof k_allies / sizeof k_allies[0]; i++)
        if (!strcasecmp(name, k_allies[i].name)) return &k_allies[i];
    return NULL;
}

int coop_ally_joints_cover(const uint32_t* have, uint32_t n_have, const uint32_t* want, uint32_t n_want)
{
    if (!n_want) return 0;
    for (uint32_t i = 0; i < n_want; i++) {
        uint32_t j = 0;
        while (j < n_have && have[j] != want[i]) j++;
        if (j == n_have) return 0;
    }
    return 1;
}

/* ---- guest memory ---- */

#include <time.h>
static uint32_t ms_now_a(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }
static int ok(uint32_t ea, uint32_t n) { return vm_base && ea >= 0x10000u && ea + n > ea && ea + n <= 0xC0000000u; }
static uint32_t rd32(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }
static uint16_t rd16(uint32_t ea) { uint16_t v; memcpy(&v, vm_base + ea, 2); return __builtin_bswap16(v); }
static void wr32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + ea, &v, 4); }
static void wrf(uint32_t ea, float f) { uint32_t u; memcpy(&u, &f, 4); wr32(ea, u); }
static float rdf(uint32_t ea) { uint32_t u = rd32(ea); float f; memcpy(&f, &u, 4); return f; }

static uint32_t ms_now(void)
{
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

/* Scratch in the unused guest page coop.c already uses (SHADOW_PAD 0x5A000000, SITE_OUT
 * 0x5A001000): the slot spec, its index list, and the ally copy of the hero record. */
#define ALLY_SPEC   0x5A00A000u   /* 0x44 bytes used (spec layout: ALLIES.md 3.1) */
#define ALLY_IDX    0x5A00A080u   /* one int: the catalog index */
#define ALLY_REC    0x5A00A100u   /* 0x280 bytes: SStepData (= SHeroData = SNpcData) */
#define REC_SIZE    0x280u

#define CHAR_MGR    0x9BF8B0u     /* character pack slots (5 x 148 B at +0x50) and catalog (+0x334) */
#define SPEC_QUEUE  0xA250F8u     /* slot-spec queue: dirty byte, vector at +4 */
#define PROXY_REG   0x9C0100u     /* proxy files by id (multimap at +0x344) */
#define TYPE_NPC    0x239u        /* SNpcData's type id (record word 0) */
#define TYPE_HERO   0x23Bu        /* SHeroData's */
#define SPEC_KIND   4             /* missions' kind; the queue sorts kind first, then score up */

enum { A_OFF, A_SUBMIT, A_WAIT, A_READY, A_FAILED };
static int g_state = -1;          /* -1: env not read yet */
static const coop_ally_def* g_def;
static int g_hero_scale;          /* PS3RECOMP_COOP_P2_SCALE=hero: keep Cole's ROOT_SCALE */
/* PS3RECOMP_COOP_P2_BODY: 3 "dop" (default): the clone stays Cole, hidden, and a CDoppelganger with the ally's
 * model copies its pose (ALLIES.md 10); 2 "anim", 1 "full", 0 "model": the clone itself spawned from an ally
 * copy of the hero record (model / +0xA0..+0x247 / and the ally's animation dictionary) -- 0 and 1 hang,
 * 2 stands in T-pose (ALLIES.md 7) */
enum { BODY_MODEL, BODY_FULL, BODY_ANIM, BODY_DOP };
static int g_body_full;
static uint32_t g_t0, g_ally_rec, g_ally_model;
#define COLE_MAX_J 128
static uint32_t g_cole_j[COLE_MAX_J], g_cole_nj, g_ally_x;   /* Cole's joint symbols; the ally rig's extra one */
static uint32_t g_ally_j[COLE_MAX_J], g_ally_nj, g_cole_model;   /* the ally's joint symbols (rig order) */
static int g_rigid_off;   /* PS3RECOMP_COOP_P2_RIGID=0: the head joints copy the neck's matrix as it is (stretched head) */
static int g_map_by_name;
static int g_head_free;
static uint32_t g_dop;   /* the ally body (CDoppelganger), 0 when none */
static struct { uint32_t j; uint8_t m[48]; } g_bind_save[64];
static uint32_t g_nbind, g_bind_tab;
static struct { uint32_t aj, cj; int own, side; float pb[3]; } g_head[256];   /* own: copy from the body's joint cj; side: arm correction 0 L, 1 R, -1 none */
static int g_chain;
static uint32_t g_nhead;
static uint32_t g_maptest;   /* PS3RECOMP_COOP_P2_MAPTEST: 1 + the probed map */   /* PS3RECOMP_COOP_P2_JMAP=name: the by-name maps (ALLIES.md 10.3: they crumple the body) */
static uint32_t g_dop_xsrc = 5;   /* PS3RECOMP_COOP_P2_XJOINT: Cole's joint that drives the ally rig's extra one */
static uint32_t g_cell, g_cell_orig;   /* the swapped entry, while a spawn runs */
/* P2/P1 skins (ALLIES.md 9) */
enum { K_OFF, K_FIND, K_WAIT, K_READY, K_FAILED };
static int g_k2 = K_OFF, g_k1_done;
static char g_k2_name[24], g_k1_name[24];
static uint32_t g_k2_idx, g_k2_fid, g_k2_pack;
static uint32_t g_site_swapped, g_site_idx_orig;

static uint32_t call6(ppu_context* c, uint32_t fn, uint32_t a, uint32_t b, uint32_t d, uint32_t e, uint32_t f, uint32_t g)
{
    ppu_context saved = *c;
    c->gpr[3] = a; c->gpr[4] = b; c->gpr[5] = d; c->gpr[6] = e; c->gpr[7] = f; c->gpr[8] = g;
    const int ran = coop_call_addr(c, fn);
    const uint32_t r = (uint32_t)c->gpr[3];
    *c = saved;
    return ran ? r : 0xFFFFFFFFu;
}
static uint32_t call(ppu_context* c, uint32_t fn, uint32_t a, uint32_t b, uint32_t d) { return call6(c, fn, a, b, d, 0, 0, 0); }

static void log_slots(const char* why)
{
    fprintf(stderr, "[coop ally] %s: character slots", why);
    for (uint32_t s = 0; s < 5; s++) {
        const uint32_t o = CHAR_MGR + 0x50u + 148u * s;
        char name[33]; memcpy(name, vm_base + o + 0x14, 32); name[32] = 0;
        fprintf(stderr, " [%u st %u idx %d %s]", s, rd32(o), (int)rd32(o + 4), name);
    }
    fprintf(stderr, "\n");
}

static void give_up(ppu_context* c, const char* why)
{
    fprintf(stderr, "[coop ally] %s: P2 stays the hero's Cole\n", why);
    if (rd32(ALLY_SPEC + 0x10) == SPEC_QUEUE) call(c, 0x003086C4u, SPEC_QUEUE, ALLY_SPEC, 0);   /* out of the queue */
    g_state = A_FAILED;
}

static void read_env(void)
{
    const char* v = getenv("PS3RECOMP_COOP_P2_CHAR");
    g_def = coop_ally_lookup(v);
    const char* s = getenv("PS3RECOMP_COOP_P2_SCALE");
    g_hero_scale = s && !strcasecmp(s, "hero");
    const char* b = getenv("PS3RECOMP_COOP_P2_BODY");
    g_body_full = !b || !b[0] ? BODY_DOP : !strcasecmp(b, "model") ? BODY_MODEL : !strcasecmp(b, "full") ? BODY_FULL
                : !strcasecmp(b, "anim") ? BODY_ANIM : BODY_DOP;
    g_state = g_def ? A_SUBMIT : A_OFF;
    { const char* rg = getenv("PS3RECOMP_COOP_P2_RIGID"); if (rg && rg[0] == '0') g_rigid_off = 1; }
    { const char* hf = getenv("PS3RECOMP_COOP_P2_HEAD"); g_head_free = hf && !strcasecmp(hf, "free"); }
    { const char* jm = getenv("PS3RECOMP_COOP_P2_JMAP"); g_map_by_name = jm && !strcasecmp(jm, "name"); }
    { const char* xj = getenv("PS3RECOMP_COOP_P2_XJOINT"); if (xj && atoi(xj) >= 0 && atoi(xj) < 88) g_dop_xsrc = (uint32_t)atoi(xj); }
    const char* k2 = getenv("PS3RECOMP_COOP_P2_SKIN"); const char* k1 = getenv("PS3RECOMP_COOP_P1_SKIN");
    if (k2 && k2[0] && strlen(k2) < sizeof g_k2_name) { snprintf(g_k2_name, sizeof g_k2_name, "%s", k2); g_k2 = K_FIND; }
    if (k1 && k1[0] && strlen(k1) < sizeof g_k1_name) snprintf(g_k1_name, sizeof g_k1_name, "%s", k1);
    if (g_def && g_k2 != K_OFF) { fprintf(stderr, "[coop skin] P2_CHAR=%s wins over P2_SKIN=%s\n", g_def->name, g_k2_name); g_k2 = K_OFF; }
    if (v && v[0] && !g_def && strcasecmp(v, "cole"))
        fprintf(stderr, "[coop ally] PS3RECOMP_COOP_P2_CHAR=%s unknown (cole, zeke, kuo, nix or another name of coop_ally.c's table, ALLIES.md 11.3): P2 is Cole\n", v);
}

/* The ally record (entry 0 of its proxy file) and its rig against Cole's. */
static int check_record(ppu_context* c, uint32_t hero)
{
    const uint32_t holder = call(c, 0x000AAFB4u, PROXY_REG, 0, g_def->sym);
    if (!ok(holder, 0x18) || rd32(holder) != g_def->sym) { fprintf(stderr, "[coop ally] proxy file 0x%X not registered (holder 0x%08X)\n", g_def->sym, holder); return 0; }
    const uint32_t ents = rd32(holder + 0x10), n = rd32(holder + 0x14);
    const uint32_t cell = n && ok(ents, 0x44) ? rd32(ents) : 0;
    const uint32_t rec = ok(cell, 4) ? rd32(cell) : 0;
    if (!ok(rec, REC_SIZE) || rd32(rec) != TYPE_NPC) { fprintf(stderr, "[coop ally] proxy 0x%X entry 0 record 0x%08X type 0x%X is not an SNpcData\n", g_def->sym, rec, ok(rec, 4) ? rd32(rec) : 0); return 0; }
    const uint32_t hrec = rd32(hero + 0x14);
    if (!ok(hrec, REC_SIZE) || rd32(hrec) != TYPE_HERO) { fprintf(stderr, "[coop ally] hero record 0x%08X is not an SHeroData\n", hrec); return 0; }
    uint32_t m[2] = { rd32(rec + 0x110), rd32(hrec + 0x110) }, cnt[2], first[2];
    static uint32_t names[2][1024];
    for (int k = 0; k < 2; k++) {
        if (!ok(m[k], 0x24)) { fprintf(stderr, "[coop ally] model 0x%08X unreadable\n", m[k]); return 0; }
        cnt[k] = rd32(m[k] + 0x1C); first[k] = rd16(m[k] + 2);
        const uint32_t arr = rd32(m[k] + 0x20);
        if (cnt[k] > 1024 || first[k] >= cnt[k] || cnt[k] != rd16(m[k]) || !ok(arr, 4 * cnt[k])) { fprintf(stderr, "[coop ally] model 0x%08X name table bad (n %u first %u)\n", m[k], cnt[k], first[k]); return 0; }
        for (uint32_t i = 0; i < cnt[k]; i++) names[k][i] = rd32(arr + 4 * i);
    }
    /* joints are names[first..n): Cole 88, every NPC rig 89 (ALLIES.md 2.4) */
    if (!coop_ally_joints_cover(names[0] + first[0], cnt[0] - first[0], names[1] + first[1], cnt[1] - first[1])) {
        fprintf(stderr, "[coop ally] %s's rig lacks some of Cole's %u joint names%s\n", g_def->pack, cnt[1] - first[1], g_body_full == BODY_DOP ? " (the body maps by chain or by bind position: going on)" : "");
        if (g_body_full != BODY_DOP) return 0;
    }
    g_ally_rec = rec; g_ally_model = m[0];
    g_cole_nj = cnt[1] - first[1] > COLE_MAX_J ? COLE_MAX_J : cnt[1] - first[1];
    memcpy(g_cole_j, names[1] + first[1], 4 * g_cole_nj);
    g_ally_x = cnt[0] - first[0] == g_cole_nj + 1 ? names[0][first[0] + 6] : 0;   /* the NPC rigs' extra joint (index 6) */
    g_ally_nj = cnt[0] - first[0] > COLE_MAX_J ? COLE_MAX_J : cnt[0] - first[0];
    memcpy(g_ally_j, names[0] + first[0], 4 * g_ally_nj);
    g_cole_model = m[1];
    fprintf(stderr, "[coop ally] %s: record 0x%08X model 0x%08X, %u joints (Cole %u, all covered), ROOT_SCALE %.3f (Cole %.3f)\n",
            g_def->pack, rec, m[0], cnt[0] - first[0], cnt[1] - first[1],
            (double)rdf(rec + 0x250), (double)rdf(hrec + 0x250));
    return 1;
}


/* ---- Cole's skins (ALLIES.md 9): the CHeroSite's own table, a second 0xE pack for P2 ---- */

static uint32_t hero_site(uint32_t hero)
{
    const uint32_t x = ok(hero, 0x20) ? rd32(hero + 0x18) : 0, c1 = ok(x, 0x20) ? rd32(x + 0x1C) : 0;
    const uint32_t site = ok(c1, 0x38) ? rd32(c1 + 0x34) : 0;
    return ok(site, 0xB0) && rd32(site) == 0x8DE0F8u ? site : 0;   /* CHeroSite's vtable */
}
/* the site's skin table: {name string, file id, text id, unlock}; names are "cole_default"... */
static int skin_entry(uint32_t site, uint32_t i, char* name, size_t cap, uint32_t* fid)
{
    const uint32_t sd = rd32(site + 0x14), tab = rd32(sd + 0x98);
    if (i >= rd32(sd + 0x9C) || !ok(tab + 16 * i, 16)) return 0;
    const uint32_t str = rd32(tab + 16 * i);
    if (!ok(str, 2 + cap)) return 0;
    memcpy(name, vm_base + str + 2, cap - 1); name[cap - 1] = 0;
    *fid = rd32(tab + 16 * i + 4);
    return 1;
}
/* "kessler" or "cole_kessler" -> index, or -1 */
static int skin_find(uint32_t site, const char* want)
{
    const uint32_t n = rd32(rd32(site + 0x14) + 0x9C);
    for (uint32_t i = 0; i < n && i < 32; i++) {
        char nm[24]; uint32_t fid;
        if (!skin_entry(site, i, nm, sizeof nm, &fid)) continue;
        if (!strcasecmp(nm, want) || (!strncasecmp(nm, "cole_", 5) && !strcasecmp(nm + 5, want))) return (int)i;
    }
    return -1;
}
static void skin_list(uint32_t site)
{
    const uint32_t n = rd32(rd32(site + 0x14) + 0x9C);
    fprintf(stderr, "[coop skin] the hero site's skins:");
    for (uint32_t i = 0; i < n && i < 32; i++) { char nm[24]; uint32_t fid; if (skin_entry(site, i, nm, sizeof nm, &fid)) fprintf(stderr, " [%u %s file 0x%X]", i, nm, fid); }
    fprintf(stderr, " (current %u)\n", rd32(site + 0xA8));
}
static int pack_loaded(uint32_t pack) { return ok(pack, 0x50) && (int8_t)vm_base[pack + 0x4C] > 14; }

/* P2's skin. Only the skin the hero site has loaded can be spawned: a second 0xE pack never loads in
 * a running world (measured, ALLIES.md 9.2: requested with func_000AA8EC it stays queued, +8 = 1, and the
 * registry flush func_000AAD1C then never returns -- the game hangs). So a P2 skin other than P1's is
 * refused and logged; P1_SKIN (the game's own change, both players) is the way to another costume. */
static int skin_ready(ppu_context* c, uint32_t hero)
{
    (void)c;
    if (g_k2 != K_FIND) return 1;
    const uint32_t site = hero_site(hero);
    if (!site) { g_k2 = K_FAILED; return 1; }
    skin_list(site);
    const int i = skin_find(site, g_k2_name);
    char nm[24];
    if (i < 0 || !skin_entry(site, (uint32_t)i, nm, sizeof nm, &g_k2_fid)) { fprintf(stderr, "[coop skin] P2 skin \"%s\" not in the table\n", g_k2_name); g_k2 = K_FAILED; return 1; }
    if ((uint32_t)i == rd32(site + 0xA8)) fprintf(stderr, "[coop skin] P2 wears %s, the skin the world loaded\n", nm);
    else fprintf(stderr, "[coop skin] P2 skin %s differs from the loaded one (%u): the game keeps one hero skin pack, so P2 wears P1's; set p1_skin to change both\n", nm, rd32(site + 0xA8));
    g_k2 = K_FAILED;
    return 1;
}

/* ---- skins_all: every hero skin can be worn, and the save is never asked to say so ----
 * The unlock of a skin is the 4th word of its table entry (siteData+0x98, 16 B each): -1 = always, else an id for
 * func_00422AA0(0xABB170, id), a byte of the save's flags. The game checks it when the skin is picked (the menu's
 * AVAILABLE_SKINS), when the choice is made (func_00158A3C's callers) and again when a world builds the site
 * (func_00158B18: a skin that is not open falls back to the first one that is). All three read the table entry, so
 * the entry is what is changed here: -1 in RAM, the real value kept aside. The flags themselves (what the save
 * writes) are never touched. Off ([coop] skins_all = 0), the real values go back. */
static uint32_t skin_table(uint32_t site, uint32_t* count);
static int g_sk_all = -1;                       /* PS3RECOMP_COOP_SKINS_ALL (default 1); coop_skins_set_all */
static uint32_t g_sk_ptbl, g_sk_real[32];       /* the table last seen and the unlock words it came with */
static uint32_t g_sk_real_n;

static int sk_all(void)
{
    if (g_sk_all < 0) {
        const char* v = getenv("PS3RECOMP_COOP_SKINS_ALL");
        const char* f = getenv("PS3RECOMP_COOP_P1_SKIN_FORCE");   /* the old test switch: the same thing, without the flag write */
        g_sk_all = (f && f[0] == '1') || !v || !v[0] || v[0] != '0';
    }
    return g_sk_all;
}
/* 1 when the save itself has the skin (or it is always there): what the game would say without skins_all. */
static int sk_real_open(ppu_context* c, uint32_t i)
{
    const uint32_t u = i < g_sk_real_n ? g_sk_real[i] : 0xFFFFFFFFu;
    return u == 0xFFFFFFFFu || (call(c, 0x00422AA0u, 0xABB170u, u, 0) & 0xFF) != 0;
}
/* Idempotent, once a frame: a table seen for the first time is read, then the entries are set to what skins_all
 * says. A world that builds its own table starts with the real values; the tick of its first frame puts -1 back. */
static void skins_patch(uint32_t site)
{
    uint32_t n = 0;
    const uint32_t tbl = skin_table(site, &n);
    if (!tbl) return;
    if (tbl != g_sk_ptbl || n != g_sk_real_n) {
        const int moved = g_sk_ptbl && tbl != g_sk_ptbl;
        for (uint32_t i = 0; i < n && i < 32; i++) g_sk_real[i] = rd32(tbl + 16 * i + 0xC);
        g_sk_ptbl = tbl; g_sk_real_n = n;
        fprintf(stderr, "[coop skin] unlock table %s at 0x%08X:", moved ? "is a new one" : "seen", tbl);
        for (uint32_t i = 0; i < n && i < 32; i++) fprintf(stderr, " %d", (int)g_sk_real[i]);
        fprintf(stderr, " (skins_all %d)\n", sk_all());
    }
    for (uint32_t i = 0; i < n && i < 32; i++) {
        const uint32_t want = sk_all() ? 0xFFFFFFFFu : g_sk_real[i];
        if (rd32(tbl + 16 * i + 0xC) != want) wr32(tbl + 16 * i + 0xC, want);
    }
}

/* P1: the game's own SET_CURRENT_SKIN_AND_RELOAD (func_00158A3C(site, file id)): saves the
 * choice in the game state and reloads the world, once. 0 = a reload is on its way. */
static int p1_skin(ppu_context* c, uint32_t hero)
{
    if (g_k1_done || !g_k1_name[0]) return 1;
    const uint32_t site = hero_site(hero);
    if (!site) return 1;
    g_k1_done = 1;
    const int i = skin_find(site, g_k1_name);
    char nm[24]; uint32_t fid;
    if (i < 0 || !skin_entry(site, (uint32_t)i, nm, sizeof nm, &fid)) { skin_list(site); fprintf(stderr, "[coop skin] P1 skin \"%s\" not in the table\n", g_k1_name); return 1; }
    if ((uint32_t)i == rd32(site + 0xA8)) { fprintf(stderr, "[coop skin] P1 already wears %s\n", nm); return 1; }
    /* AVAILABLE_SKINS (0x158CBC) lists a skin only when its unlock (entry +0xC, -1 = always) passes
     * func_00422AA0(0xABB170, id); a locked one would cost a world reload and come back as default.
     * With skins_all the entry says -1 (skins_patch). */
    skins_patch(site);
    { const uint32_t unlock = rd32(rd32(rd32(site + 0x14) + 0x98) + 16 * (uint32_t)i + 0xC);
      if (unlock != 0xFFFFFFFFu && (call(c, 0x00422AA0u, 0xABB170u, unlock, 0) & 0xFF) == 0) {
          fprintf(stderr, "[coop skin] P1 skin %s is locked in this save (unlock %d): not applied (skins_all = 0)\n", nm, (int)unlock); return 1; } }
    fprintf(stderr, "[coop skin] P1 -> %s (file 0x%X): the game's skin change, the world reloads\n", nm, fid);
    call(c, 0x00158A3Cu, site, fid, 0);
    return 0;
}

/* The game's skin unlock flags: func_00422AA0(0xABB170, id) reads one byte, flags[id], at
 * *(*(TOC - 0x79E4) - 0x8000) + id (read from the lifted function). */
static uint32_t unlock_flag_addr(ppu_context* c, uint32_t id)
{
    const uint32_t toc = (uint32_t)c->gpr[2];
    if (id >= 0x1000u || toc < 0x10000u || !ok(toc - 0x79E4u, 4)) return 0;
    const uint32_t p = rd32(toc - 0x79E4u);
    if (p < 0x10000u + 0x8000u || !ok(p - 0x8000u, 4)) return 0;
    const uint32_t base = rd32(p - 0x8000u);
    return base >= 0x10000u && base + id >= base ? base + id : 0;
}


/* The site's skin table, or 0 when the memory does not look like one (a world being torn down). */
static uint32_t skin_table(uint32_t site, uint32_t* count)
{
    const uint32_t sd = ok(site, 0xB0) ? rd32(site + 0x14) : 0;
    if (!ok(sd, 0xA0)) return 0;
    const uint32_t n = rd32(sd + 0x9C), tbl = rd32(sd + 0x98);
    if (n == 0 || n > 32 || !ok(tbl, 16 * n)) return 0;
    *count = n;
    return tbl;
}

/* ---- the Skins page (coop_ally.h) ---- */
#include <pthread.h>
#define HERO_PAD0   0x00A058D0u   /* the pad the hero reads while the player has him (CLONE_MOTION.md 1.3); a menu, a cutscene or a script takes the focus: the null pad 0xA065F0 */
#define SKIN_SAVE_S 0x009F7620u   /* CGameState: the skin choice and the save's flags */
enum { SKB_NONE = 0, SKB_LOADING, SKB_SCENE, SKB_DEAD, SKB_SETTLE };
static pthread_mutex_t g_sk_m = PTHREAD_MUTEX_INITIALIZER;
static coop_skin_info g_sk_list[8];
static int g_sk_n;
static char g_sk_req[24], g_sk_state_name[24];
static int g_sk_state, g_sk_block, g_sk_retried;
static uint32_t g_sk_t_snap, g_sk_apply_ms, g_sk_free_ms, g_sk_ok_ms, g_sk_save_ms;
static int g_sk_gen, g_sk_res;
static char g_sk_res_name[24];

int coop_skins_snapshot(coop_skin_info* out, int cap)
{
    pthread_mutex_lock(&g_sk_m);
    int n = g_sk_n < cap ? g_sk_n : cap;
    for (int i = 0; i < n; i++) out[i] = g_sk_list[i];
    pthread_mutex_unlock(&g_sk_m);
    return n;
}

void coop_skin_request(const char* name)
{
    if (!name || !name[0] || strlen(name) >= sizeof g_sk_req) return;
    pthread_mutex_lock(&g_sk_m);
    snprintf(g_sk_req, sizeof g_sk_req, "%s", name);
    snprintf(g_sk_state_name, sizeof g_sk_state_name, "%s", name);
    g_sk_state = SKIN_ASKED;
    g_sk_block = SKB_NONE;
    g_sk_retried = 0;
    pthread_mutex_unlock(&g_sk_m);
}

void coop_skin_cancel(void)
{
    pthread_mutex_lock(&g_sk_m);
    g_sk_req[0] = 0;
    if (g_sk_state == SKIN_ASKED || g_sk_state == SKIN_WAITING) g_sk_state = SKIN_IDLE;
    pthread_mutex_unlock(&g_sk_m);
}

int coop_skin_state(char* name, size_t cap)
{
    pthread_mutex_lock(&g_sk_m);
    const int st = g_sk_state;
    if (name && cap) snprintf(name, cap, "%s", g_sk_state_name);
    pthread_mutex_unlock(&g_sk_m);
    return st;
}

int coop_skin_blocker(void)
{
    pthread_mutex_lock(&g_sk_m);
    const int b = g_sk_block;
    pthread_mutex_unlock(&g_sk_m);
    return b;
}

int coop_skin_result(int* gen, char* name, size_t cap)
{
    pthread_mutex_lock(&g_sk_m);
    const int r = g_sk_res;
    if (gen) *gen = g_sk_gen;
    if (name && cap) snprintf(name, cap, "%s", g_sk_res_name);
    pthread_mutex_unlock(&g_sk_m);
    return r;
}

int  coop_skins_all(void) { return sk_all(); }
void coop_skins_set_all(int on) { g_sk_all = on ? 1 : 0; }

/* The hero can be swapped out of the world right now: the player holds him (his pad is the real one: a pause, a
 * dialogue, a cutscene or a script that took the focus swaps it for the null pad), and he is not dying. */
static int skin_blocker(uint32_t hero)
{
    if (!ok(hero, 0x7E0)) return SKB_LOADING;
    { static int pad_check = -1;
      if (pad_check < 0) { const char* v = getenv("PS3RECOMP_COOP_SKIN_PAD_CHECK"); pad_check = !(v && v[0] == '0'); }
      if (pad_check && rd32(hero + 0x2B4) != HERO_PAD0) return SKB_SCENE; }
    if (rdf(hero + 0x7C0) <= rdf(hero + 0x7D0)) return SKB_DEAD;
    return SKB_NONE;
}

/* PS3RECOMP_COOP_SKIN_TEST_SAVE=1: once a change went through, one autosave is asked (the way the game asks it after
 * its own skin change) and the save's unlock flags are logged before it: the save must hold what it held. */
static void skin_flags_log(ppu_context* c, const char* when)
{
    const uint32_t base = unlock_flag_addr(c, 0);
    if (!base || !ok(base, 64)) { fprintf(stderr, "[coop skin] flags %s: no table\n", when); return; }
    fprintf(stderr, "[coop skin] flags %s (0x%08X):", when, base);
    for (uint32_t i = 0; i < 16; i++) fprintf(stderr, " %u", vm_base[base + i]);
    fprintf(stderr, "\n");
}

void coop_skins_tick(ppu_context* c, uint32_t hero, uint32_t age_ms)
{
    const uint32_t site = hero ? hero_site(hero) : 0;
    uint32_t tbl_n = 0;
    const uint32_t tbl = site ? skin_table(site, &tbl_n) : 0;
    const uint32_t now = ms_now_a() | 1u;
    pthread_mutex_lock(&g_sk_m);
    if (!site || !tbl) { g_sk_n = 0; g_sk_block = SKB_LOADING; pthread_mutex_unlock(&g_sk_m); return; }
    int st = g_sk_state;
    char want[24];
    memcpy(want, g_sk_state_name, sizeof want);
    pthread_mutex_unlock(&g_sk_m);
    skins_patch(site);
    pthread_mutex_lock(&g_sk_m);
    if (g_sk_state != SKIN_WAITING) g_sk_block = skin_blocker(hero);   /* live, for the page's picture-taking; a waiting request sets its own */
    pthread_mutex_unlock(&g_sk_m);

    { /* PS3RECOMP_COOP_SKIN_TEST_REQ=<skin>[@<ms>]: the request the page would make, at <ms> (default 9000) of the hero's age (tests) */
      static int fired; const char* tr = getenv("PS3RECOMP_COOP_SKIN_TEST_REQ");
      if (tr && tr[0] && !fired) {
          char nm[24]; snprintf(nm, sizeof nm, "%s", tr); char* at = strchr(nm, '@');
          const uint32_t ms = at ? (uint32_t)atoi(at + 1) : 9000u; if (at) *at = 0;
          const char* tf = getenv("PS3RECOMP_COOP_SKIN_TEST_REQ_FILE");   /* set: the request waits for that file to exist */
          if (tf && tf[0] ? access(tf, F_OK) == 0 : age_ms >= ms) { fired = 1; fprintf(stderr, "[coop skin] test: asking for %s\n", nm); coop_skin_request(nm); }
      } }

    /* a change is in flight: the first tick of a world built after it says how it went */
    if (st == SKIN_CHANGING && age_ms + 300u < now - g_sk_apply_ms) {
        const int i = skin_find(site, want);
        const int worn = i >= 0 && (uint32_t)i == rd32(site + 0xA8);
        if (worn) {
            fprintf(stderr, "[coop skin] menu: P1 wears %s (the world took %u ms to come back)\n", want, now - g_sk_apply_ms - age_ms);
            g_sk_ok_ms = now;
        } else if (!g_sk_retried) {   /* the new world built its table before the unlock was set: once more, now that it is */
            fprintf(stderr, "[coop skin] menu: the new world wears skin %u, not %s: asking again\n", rd32(site + 0xA8), want);
            pthread_mutex_lock(&g_sk_m);
            snprintf(g_sk_req, sizeof g_sk_req, "%s", want);
            g_sk_state = st = SKIN_ASKED; g_sk_retried = 1;
            pthread_mutex_unlock(&g_sk_m);
        } else {
            fprintf(stderr, "[coop skin] menu: the world came back with skin %u, not %s\n", rd32(site + 0xA8), want);
        }
        if (st == SKIN_CHANGING) {
            pthread_mutex_lock(&g_sk_m);
            g_sk_state = st = SKIN_IDLE;
            g_sk_res = worn ? SKIN_IDLE : SKIN_FAILED; g_sk_gen++;
            snprintf(g_sk_res_name, sizeof g_sk_res_name, "%s", want);
            pthread_mutex_unlock(&g_sk_m);
        }
    }

    /* a request waits for a moment the hero can be swapped out: held by the player, alive, for 400 ms running */
    char req[24] = "";
    pthread_mutex_lock(&g_sk_m);
    if (st != SKIN_CHANGING) memcpy(req, g_sk_req, sizeof req);
    pthread_mutex_unlock(&g_sk_m);
    if (req[0]) {
        int blk = skin_blocker(hero);
        if (blk) g_sk_free_ms = 0;
        else if (!g_sk_free_ms) g_sk_free_ms = now;
        if (!blk && now - g_sk_free_ms < 400u) blk = SKB_SETTLE;
        if (blk) {
            static int last_blk;
            if (blk != last_blk) { last_blk = blk; fprintf(stderr, "[coop skin] menu: \"%s\" waits (%s; pad 0x%08X)\n", req,
                                    blk == SKB_SCENE ? "the player does not hold the hero: a menu, a dialogue or a cutscene" : blk == SKB_DEAD ? "the hero is dying" : blk == SKB_LOADING ? "no hero yet" : "settling", ok(hero, 0x2B8) ? rd32(hero + 0x2B4) : 0); }
            pthread_mutex_lock(&g_sk_m);
            if (g_sk_req[0]) { g_sk_state = SKIN_WAITING; g_sk_block = blk; }
            pthread_mutex_unlock(&g_sk_m);
        } else {
            int res = SKIN_UNKNOWN;
            const int i = skin_find(site, req);
            char nm[24]; uint32_t fid;
            if (i >= 0 && skin_entry(site, (uint32_t)i, nm, sizeof nm, &fid)) {
                const uint32_t unlock = (uint32_t)i < tbl_n ? rd32(tbl + 16 * (uint32_t)i + 0xC) : 0xFFFFFFFFu;
                const int open = unlock == 0xFFFFFFFFu || (call(c, 0x00422AA0u, 0xABB170u, unlock, 0) & 0xFF) != 0;
                if ((uint32_t)i == rd32(site + 0xA8)) res = SKIN_SAME;
                else if (!open) res = SKIN_LOCKED;   /* skins_all off and the save does not have it */
                else {
                    fprintf(stderr, "[coop skin] menu: P1 -> %s (file 0x%X, unlock %d, skins_all %d): the game's skin change, the world reloads\n", nm, fid, (int)unlock, sk_all());
                    if (getenv("PS3RECOMP_COOP_SKIN_TEST_SAVE")) skin_flags_log(c, "before the change");
                    g_sk_apply_ms = now;
                    call(c, 0x00158A3Cu, site, fid, 0);
                    res = SKIN_CHANGING;
                }
            } else {
                fprintf(stderr, "[coop skin] menu: \"%s\" is not in the skin table\n", req);
            }
            pthread_mutex_lock(&g_sk_m);
            g_sk_req[0] = 0;
            g_sk_state = res;
            pthread_mutex_unlock(&g_sk_m);
            g_sk_free_ms = 0;
            if (res == SKIN_CHANGING) return;   /* the hero is going away: no snapshot from a dying site */
        }
    }

    /* the save test: one autosave after a change, flags in the log on both sides of it */
    if (g_sk_ok_ms && now - g_sk_ok_ms > 2500u) {
        g_sk_ok_ms = 0;
        if (getenv("PS3RECOMP_COOP_SKIN_TEST_SAVE")) {
            skin_flags_log(c, "after the change");
            const uint32_t may = call(c, 0x00125804u, SKIN_SAVE_S, 0, 0);
            call(c, 0x00127EDCu, SKIN_SAVE_S, 1, 0);
            g_sk_save_ms = now;
            fprintf(stderr, "[coop skin] test: autosave asked (func_00127EDC(S, 1), may save now %u)\n", may & 0xFF);
        }
    }
    if (g_sk_save_ms && now - g_sk_save_ms > 8000u) { g_sk_save_ms = 0; skin_flags_log(c, "8 s after the autosave"); }

    if (now - g_sk_t_snap < 500u && g_sk_n) return;
    g_sk_t_snap = now;
    coop_skin_info tmp[8];
    int n = 0;
    const uint32_t cnt = tbl_n, cur = rd32(site + 0xA8);
    for (uint32_t i = 0; i < cnt && n < 8; i++) {
        char nm[24]; uint32_t fid;
        if (!skin_entry(site, i, nm, sizeof nm, &fid)) continue;
        memcpy(tmp[n].name, nm, sizeof tmp[n].name);
        tmp[n].owned = sk_real_open(c, i);
        tmp[n].open = sk_all() || tmp[n].owned;
        tmp[n].current = i == cur;
        n++;
    }
    pthread_mutex_lock(&g_sk_m);
    for (int i = 0; i < n; i++) g_sk_list[i] = tmp[i];
    g_sk_n = n;
    pthread_mutex_unlock(&g_sk_m);
}

int coop_ally_solo_skin(ppu_context* c, uint32_t hero)
{
    if (g_state < 0) read_env();
    if (!g_k1_name[0]) return 1;
    static int listed;
    if (!listed) {
        const uint32_t site = hero_site(hero);
        if (!site) return 1;
        uint32_t n = 0;
        const uint32_t tbl = skin_table(site, &n);
        if (!tbl) return 1;
        skins_patch(site);
        skin_list(site);
        /* one line per skin: in this save or not (the save's own answer, whatever skins_all says) */
        for (uint32_t i = 0; i < n; i++) {
            char nm[24]; uint32_t fid;
            if (!skin_entry(site, i, nm, sizeof nm, &fid)) continue;
            fprintf(stderr, "[skin status] %s %s\n", nm, sk_real_open(c, i) ? "open" : "locked");
        }
        listed = 1;
    }
    return p1_skin(c, hero);
}

int coop_ally_ready(struct ppu_context* c, uint32_t hero)
{
    if (g_state < 0) read_env();
    if (!p1_skin(c, hero)) return 0;
    if (!g_def && !skin_ready(c, hero)) return 0;
    switch (g_state) {
    case A_OFF: case A_READY: case A_FAILED: return 1;
    case A_SUBMIT: {
        const uint32_t idx = call(c, 0x0007F154u, CHAR_MGR, g_def->sym, 0);
        if ((int32_t)idx < 0 || idx > 0x7F) { give_up(c, "character not in the catalog"); return 1; }
        memset(vm_base + ALLY_SPEC, 0, 0x80);
        call(c, 0x00307D6Cu, ALLY_SPEC, SPEC_KIND, 0);       /* spec ctor (kind) */
        wr32(ALLY_IDX, idx);
        call(c, 0x00307FFCu, ALLY_SPEC, 1, ALLY_IDX);        /* its character list */
        wrf(ALLY_SPEC + 0x34, -1.0e30f);                     /* the lowest score sorts first */
        call(c, 0x003087CCu, SPEC_QUEUE, ALLY_SPEC, 0);      /* submit: marks the queue dirty */
        g_t0 = ms_now(); g_state = A_WAIT;
        fprintf(stderr, "[coop ally] P2 as %s: asked for pack %s (catalog index %u, symbol 0x%X) through the slot queue\n",
                g_def->name, g_def->pack, idx, g_def->sym);
        return 0;
    }
    case A_WAIT: {
        const uint32_t loaded = call(c, 0x003082A4u, ALLY_SPEC, 0, 0) & 0xFF;
        if (loaded == 1) {
            fprintf(stderr, "[coop ally] pack %s in after %u ms\n", g_def->pack, ms_now() - g_t0);
            log_slots("loaded");
            if (!check_record(c, hero)) { give_up(c, "ally record check failed"); return 1; }
            g_state = A_READY;
            return 1;
        }
        if (ms_now() - g_t0 > 30000u) { log_slots("timeout"); give_up(c, "pack not in after 30 s"); return 1; }
        return 0;
    }
    }
    return 1;
}

int coop_ally_swap_in(struct ppu_context* c, uint32_t site, uint32_t hero)
{
    g_cell = 0; g_site_swapped = 0;
    if (g_k2 == K_READY) {
        if (!pack_loaded(g_k2_pack)) { fprintf(stderr, "[coop skin] P2's skin pack went out: this clone wears the hero's\n"); return 0; }
        g_site_swapped = site; g_site_idx_orig = rd32(site + 0xA8);
        wr32(site + 0xA8, g_k2_idx);                         /* func_00158998 spawns the file of [site+0xA8] */
        fprintf(stderr, "[coop skin] clone spawn with skin %u (file 0x%X; the hero's %u)\n", g_k2_idx, g_k2_fid, g_site_idx_orig);
        return 1;
    }
    if (g_state != A_READY || g_body_full == BODY_DOP) return 0;   /* dop: the clone spawns as Cole */
    if ((call(c, 0x003082A4u, ALLY_SPEC, 0, 0) & 0xFF) != 1) { fprintf(stderr, "[coop ally] pack %s went out: this clone is Cole\n", g_def->pack); return 0; }
    const uint32_t sd = rd32(site + 0x14);
    if (!ok(sd, 0xA0)) return 0;
    const uint32_t tab = rd32(sd + 0x98), cur = rd32(site + 0xA8);
    if (cur >= rd32(sd + 0x9C) || !ok(tab + 16 * cur, 16)) return 0;
    const uint32_t fid = rd32(tab + 16 * cur + 4);
    const uint32_t holder = call(c, 0x000AAFB4u, PROXY_REG, rd32(sd + 8), fid);   /* as func_002A2B78 finds it */
    const uint32_t ents = ok(holder, 0x18) ? rd32(holder + 0x10) : 0;
    const uint32_t cell = ok(ents, 0x44) ? rd32(ents) : 0;
    const uint32_t hrec = rd32(hero + 0x14);
    if (!ok(cell, 4) || rd32(cell) != hrec) { fprintf(stderr, "[coop ally] hero file 0x%X entry 0 (cell 0x%08X) is not the hero record 0x%08X\n", fid, cell, hrec); return 0; }
    memcpy(vm_base + ALLY_REC, vm_base + hrec, REC_SIZE);
    wr32(ALLY_REC + 0x0C, 0x10000u);                         /* reference count: never dropped to 0 */
    wr32(ALLY_REC + 0x110, g_ally_model);                    /* the ally's model and rig */
    if (g_body_full != BODY_MODEL) memcpy(vm_base + ALLY_REC + 0xA0, vm_base + g_ally_rec + 0xA0, 0x248 - 0xA0);   /* ALLIES.md 2.5 */
    if (g_body_full == BODY_ANIM) wr32(ALLY_REC + 0x24, rd32(g_ally_rec + 0x24));   /* the ally's own animation dictionary */
    if (!g_hero_scale) for (uint32_t o = 0x250; o < 0x25C; o += 4) wr32(ALLY_REC + o, rd32(g_ally_rec + o));   /* ROOT_SCALE */
    g_cell = cell; g_cell_orig = hrec;
    wr32(cell, ALLY_REC);
    fprintf(stderr, "[coop ally] clone spawn from the ally copy 0x%08X (hero file 0x%X, entry cell 0x%08X, body %s)\n", ALLY_REC, fid, cell, g_body_full == BODY_ANIM ? "anim" : g_body_full == BODY_FULL ? "full" : "model");
    return 1;
}

void coop_ally_swap_out(void)
{
    if (g_site_swapped) { wr32(g_site_swapped + 0xA8, g_site_idx_orig); g_site_swapped = 0; }
    if (!g_cell) return;
    wr32(g_cell, g_cell_orig);
    g_cell = 0;
}

/* ---- BODY_DOP (ALLIES.md 10): the ally's body as a CDoppelganger that copies the hidden Cole clone's pose ----
 *
 * SDoppelgangerData (type 0x27B) is an SSoData (0x250 B, no field of its own), so the first 0x250 B of the
 * ally's SNpcData with the type word changed make one whose model (+0x110) is the ally's. CDoppelganger::vf33
 * (0x14840) runs CSo::vf33 (its own pose job, a T-pose: it has no CAnimation) and then, with a wrapped object,
 * overwrites its own joint matrices with the wrapped one's through its joint maps (+0x2B0 data, +0x2B4
 * count, 0x70 B each, matched by joint name on both rigs at WRAP). The maps live inline for 32 (+0x2C0 up to
 * the paradigms at +0x10C0) with no bound check, so the vector's data pointer goes to a scratch array big
 * enough for Cole's 88 joints. */
#define DOP_REC     0x5A00B000u   /* 0x250 B: the SDoppelgangerData */
#define DOP_ARGS    0x5A00B400u   /* 0x40 B: script-method argument cells (vectors at +0x10/+0x20/+0x30) */
#define DOP_MAPS    0x5A00C000u   /* COLE_MAX_J x 0x70 B */
#define DOP_MAP_SZ  0x70u
#define TYPE_DOP    0x27Bu
#define VT_DOP      0x8D4E18u
#define DOP_SO_SIZE 0x250u
static uint32_t g_dop_cl, g_dop_hero, g_dop_t0, g_dop_log_ms;
static int g_dop_tried, g_dop_logs;
static uint32_t g_cl_seen, g_cl_seen_ms;

static void bind_restore(void)
{
    for (uint32_t i = 0; i < g_nbind; i++) if (ok(g_bind_tab, 48 * (g_bind_save[i].j + 1))) memcpy(vm_base + g_bind_tab + 48 * g_bind_save[i].j, g_bind_save[i].m, 48);
    g_nbind = 0;
}
static void dop_drop(ppu_context* c, const char* why)
{
    bind_restore();
    if (g_dop && ok(g_dop, 0x1CF0) && rd32(g_dop) == VT_DOP) {
        wr32(g_dop + 0x2B4, 0); wr32(g_dop + 0x2B0, g_dop + 0x2C0);   /* the maps back inline (empty) before it goes */
        call(c, 0x001B1AC8u, g_dop, 0, 0);                            /* UNSPAWN */
        fprintf(stderr, "[coop ally] doppelganger 0x%08X unspawned (%s)\n", g_dop, why);
    }
    g_dop = 0; g_dop_cl = 0;
}

/* Hide every geometry group of the clone's model: CSo::REMOVE_GEOM (func_0030BA6C(obj, group)) sets bit 3
 * of each glob entry with that key ([obj+0x128]+0x54, 16 B each, count [[obj+0x128]+0x30]+4). */
static int hide_body(ppu_context* c, uint32_t o)
{
    const uint32_t ro = rd32(o + 0x128);
    if (!ok(ro, 0x60)) return -1;
    const uint32_t g = rd32(ro + 0x30), ents = rd32(ro + 0x54);
    const uint32_t n = ok(g, 8) ? rd32(g + 4) : 0;
    if (!n || n > 512 || !ok(ents, 16 * n)) return -1;
    uint32_t keys[64]; int nk = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t p = rd32(ents + 16 * i + 4) & ~0xFu;
        if (!ok(p, 4)) continue;
        const uint32_t k = rd32(p);
        int seen = 0;
        for (int j = 0; j < nk; j++) if (keys[j] == k) seen = 1;
        if (!seen && nk < 64) keys[nk++] = k;
    }
    for (int j = 0; j < nk; j++) call(c, 0x0030BA6Cu, o, keys[j], 0);
    uint32_t hidden = 0;
    for (uint32_t i = 0; i < n; i++) if (vm_base[ents + 16 * i] & 8) hidden++;
    fprintf(stderr, "[coop ally] clone body hidden: %u of %u glob entries (%d groups)\n", hidden, n, nk);
    return (int)hidden;
}

/* A joint's bind position from its entry in the model's bind table ([[model+0x14]+0x24], 48 B a joint, the
 * 3x4 inverse bind [R|t], rows at +0/+16/+32, as func_00032D40 reads it): p = -R^T t. */
static uint8_t g_map_rigid[COLE_MAX_J + 1];
static uint32_t g_map_aj[COLE_MAX_J + 1], g_map_cj[COLE_MAX_J + 1];
static void rd34(uint32_t model, uint32_t j, float m[12])
{
    const uint32_t tab = rd32(rd32(model + 0x14) + 0x24);
    for (int k = 0; k < 12; k++) m[k] = rdf(tab + 48 * j + 4 * (uint32_t)k);
}
/* 3x4 affine (column vectors, [R|t] rows) inverse */
static int inv34(const float m[12], float o[12])
{
    const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (fabsf(det) < 1e-9f) return 0;
    const float r[9] = { (e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
                         (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
                         (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det };
    for (int y = 0; y < 3; y++) {
        for (int x = 0; x < 3; x++) o[4 * y + x] = r[3 * y + x];
        o[4 * y + 3] = -(r[3 * y] * m[3] + r[3 * y + 1] * m[7] + r[3 * y + 2] * m[11]);
    }
    return 1;
}
static void mul34(const float a[12], const float b[12], float o[12])
{
    for (int y = 0; y < 3; y++) for (int x = 0; x < 4; x++)
        o[4 * y + x] = a[4 * y] * b[x] + a[4 * y + 1] * b[4 + x] + a[4 * y + 2] * b[8 + x] + (x == 3 ? a[4 * y + 3] : 0.0f);
}

/* the rigid maps: map index and O in row form (4x4) */
static struct { uint32_t map; float o[16], prev[16]; int have; } g_rigid[64];
static uint32_t g_nrigid;
static void rd44(uint32_t ea, float m[16]) { for (int k = 0; k < 16; k++) m[k] = rdf(ea + 4 * (uint32_t)k); }
static void mul44(const float a[16], const float b[16], float o[16])
{
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
        float t = 0; for (int k = 0; k < 4; k++) t += a[4 * y + k] * b[4 * k + x];
        o[4 * y + x] = t;
    }
}
/* inverse of a row-vector affine (last column 0 0 0 1) */
static int inv44a(const float m[16], float o[16])
{
    float c[12] = { m[0], m[4], m[8], m[12], m[1], m[5], m[9], m[13], m[2], m[6], m[10], m[14] };   /* column form 3x4 */
    float ic[12];
    if (!inv34(c, ic)) return 0;
    for (int y = 0; y < 3; y++) { for (int x = 0; x < 3; x++) o[4 * y + x] = ic[4 * x + y]; o[4 * y + 3] = 0; }
    o[12] = ic[3]; o[13] = ic[7]; o[14] = ic[11]; o[15] = 1;
    return 1;
}
/* once a frame: M = S^-1 * O * S for each rigid map, S = the clone's +0xF8 matrix of the source joint */
static uint32_t g_rig_frame, g_rig_calls, g_rig_frames, g_rig_en;
static float g_rig_ea, g_rig_eb;
static int g_rig_log = -1;
static int g_rig_mode = -1;   /* PS3RECOMP_COOP_P2_RIGLAG: unset (-3) = skin copy after the update (coop_ally_frame); -2 the ally's bind table; 0 a per-frame map from this frame's source, 1 last frame's, 2+ extrapolated */
static void dop_rigid_tick(uint32_t cl)
{
    /* puppet_tick can come more than once a frame: work once per game frame (0x9BFC74, the counter WRAP stamps) */
    g_rig_calls++;
    const uint32_t fr = rd32(0x9BFC74u);
    if (fr == g_rig_frame) return;
    g_rig_frame = fr; g_rig_frames++;
    if (g_rig_log < 0) g_rig_log = getenv("PS3RECOMP_COOP_P2_RIGLOG") != NULL;
    const uint32_t f8 = rd32(cl + 0xF8);
    for (uint32_t r = 0; r < g_nrigid; r++) {
        const uint32_t m = DOP_MAPS + DOP_MAP_SZ * g_rigid[r].map, si = rd32(m + 0x64);
        if (si > 255 || !ok(f8, 64 + 64 * (si + 1))) continue;
        float S0[16], S[16], Si[16], t[16], M[16];
        rd44(f8 + 64 + 64 * si, S0);
        /* +0xF8 here is the frame the body has already used: vf33 runs on the next one, a frame later
         * (measured: exact standing, 25 cm behind at a run). Extrapolate one frame, S0 * (prev^-1 * S0) */
        if (r == 0 && g_rig_log && g_rigid[0].have) {
            /* timing probe: the body's joint now (written by the last vf33) against O * S, S = last frame's / this one's */
            const uint32_t m0 = DOP_MAPS + DOP_MAP_SZ * g_rigid[0].map, di = rd32(m0 + 0x60);
            float D[16], a[16], b[16]; rd44(rd32(g_dop + 0xF8) + 64 + 64 * di, D);
            mul44(g_rigid[0].o, g_rigid[0].prev, a); mul44(g_rigid[0].o, S0, b);
            float ea = 0, eb = 0; for (int q = 12; q < 15; q++) { ea += (D[q] - a[q]) * (D[q] - a[q]); eb += (D[q] - b[q]) * (D[q] - b[q]); }
            g_rig_ea += sqrtf(ea); g_rig_eb += sqrtf(eb); g_rig_en++;
            if (g_rig_en == 60) { fprintf(stderr, "[coop ally] rig timing: mean |body - O*S_prev| %.1f, |body - O*S_now| %.1f over 60 frames\n", (double)(g_rig_ea / 60), (double)(g_rig_eb / 60)); g_rig_ea = g_rig_eb = 0; g_rig_en = 0; }
        }
        memcpy(S, S0, sizeof S);
        if (g_rigid[r].have && g_rig_mode == 1) memcpy(S, g_rigid[r].prev, sizeof S);   /* one frame back */
        else if (g_rigid[r].have && g_rig_mode >= 2) {
            float pi[16], dd[16], t2[16];
            if (inv44a(g_rigid[r].prev, pi)) { mul44(pi, S0, dd); mul44(S0, dd, S); for (int k2 = 2; k2 < g_rig_mode; k2++) { mul44(S, dd, t2); memcpy(S, t2, sizeof S); } }
        }
        memcpy(g_rigid[r].prev, S0, sizeof S0); g_rigid[r].have = 1;
        if (!inv44a(S, Si)) continue;
        mul44(Si, g_rigid[r].o, t); mul44(t, S, M);
        for (int k = 0; k < 16; k++) wrf(m + 0x10 + 4 * (uint32_t)k, M[k]);
    }
}

static int bind_pos(uint32_t model, uint32_t j, float p[3])
{
    const uint32_t tab = ok(model, 0x18) ? rd32(rd32(model + 0x14) + 0x24) : 0;
    if (!ok(tab, 48 * (j + 1))) return 0;
    float m[12];
    for (int k = 0; k < 12; k++) m[k] = rdf(tab + 48 * j + 4 * (uint32_t)k);
    /* finger joints carry scale (row norms up to 1.7 on Cole's): solve [R] p = -t instead of using R^T */
    const float a = m[0], b = m[1], cc = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + cc * (d * h - e * g);
    if (fabsf(det) < 1e-6f) return 0;
    const float r0 = -m[3], r1 = -m[7], r2 = -m[11];
    p[0] = (r0 * (e * i - f * h) - b * (r1 * i - f * r2) + cc * (r1 * h - e * r2)) / det;
    p[1] = (a * (r1 * i - f * r2) - r0 * (d * i - f * g) + cc * (d * r2 - r1 * g)) / det;
    p[2] = (a * (e * r2 - r1 * h) - b * (d * r2 - r1 * g) + r0 * (d * h - e * g)) / det;
    return 1;
}
/* every ally joint -> the nearest Cole joint in bind pose (rigs levelled at the pelvis); a tie goes to the same name */

/* ---- map by chain (ALLIES.md 10.9) ----
 * The skeleton block [model+0x14] is an Edge skeleton ("ES03" at +0x30); the int16 parent of every node is at
 * (block + 0x12) + hword[block + 0x12] (self-relative), nodes 0..n-1 being the skin joints (bone lengths
 * prove it: 15.6 cm mean against 106 cm for the other reading). Walking each skin joint up to the nearest
 * skin joint gives the two trees below, measured on zeke_militia and cole_default. They are the same rig
 * family: hips, foot helpers, spine, clavicle, shoulder, hand and five fingers on each side; the NPC rig adds
 * a neck and a 20-joint head, Cole's adds the legs (14..33) and has no head joint at all. Where both trees
 * are these, each ally joint takes its counterpart: hips, foot helpers, spine, shoulders, hands; the
 * fingers ride the hand (Cole's finger binds are scaled 1.25 and differ in length: copied one by one they
 * came out as long claws), the NPC rig's high clavicle roots (13, 41, at head height) and the head ride
 * the chest (Cole 38; with Cole's clavicles the neck was pulled by the arm swing). */
static const int8_t k_npc_tree[89] = { -1,0,1,1,3,1,5,1,7,8,9,10,11,12,13,14,15,15,17,18,19,20,17,22,23,24,25,22,27,28,29,22,31,32,33,22,35,36,37,22,15,12,41,42,43,43,45,46,47,48,45,50,51,52,53,50,55,56,57,50,59,60,61,50,63,64,65,50,43,12,69,70,71,72,72,72,72,72,72,72,72,72,72,72,72,72,72,72,72 };
static const int8_t k_cole_tree[88] = { -1,0,0,0,0,4,4,6,4,8,4,10,11,12,13,14,15,16,17,16,19,15,21,21,13,24,25,26,27,26,29,25,31,31,12,34,12,36,37,38,39,40,41,42,42,41,41,46,47,48,49,46,51,52,53,54,51,56,57,58,51,60,61,62,51,64,65,66,51,41,38,70,71,72,73,73,72,72,77,78,79,80,77,82,83,84,85,82 };
static const int16_t k_npc_to_cole[174] = { 0,4,5,6,7,8,9,10,11,12,36,37,38,38,40,41,42,46,46,46,46,46,46,46,46,46,46,46,46,46,46,46,46,46,46,46,46,46,46,46,69,38,71,72,73,77,77,77,77,77,77,77,77,77,77,77,77,77,77,77,77,77,77,77,77,77,77,77,76,101,102,103,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,13,14,15,16,17,18,24,25,26,27,28,38,-1,46,46,77,77,-1,-1,-1,104,38,4,4 };
#define NPC_HEAD_BASE 12
static uint32_t g_ally_nodes, g_cole_nodes;
/* the Edge skeleton's joint count (ES03 at block+0x30, count at +0x10) */
static uint32_t node_count(uint32_t model)
{
    const uint32_t blk = ok(model, 0x18) ? rd32(model + 0x14) : 0;
    if (!ok(blk, 0x50) || memcmp(vm_base + blk + 0x30, "ES03", 4)) return 0;
    return rd16(blk + 0x40);
}
static int skin_tree(uint32_t model, uint32_t n, int out[])
{
    const uint32_t blk = rd32(model + 0x14), total = rd16(model);
    if (!ok(blk, 0x20) || total < n || total > 1024) return 0;
    const uint32_t pt = blk + 0x12 + rd16(blk + 0x12);
    if (!ok(pt, 2 * total)) return 0;
    for (uint32_t j = 0; j < n; j++) {
        int x = (int)j, k = 0;
        do { x = (int16_t)rd16(pt + 2 * (uint32_t)x); } while (x >= (int)n && ++k < 1024);
        if (x >= (int)total || k >= 1024) return 0;
        out[j] = x < 0 ? -1 : x;
    }
    return 1;
}

/* The T/A correction of the arms. The NPC rig binds its arms out (shoulder 15 -> hand 17 at ~45 deg below the
 * horizontal), Cole's hang (41 -> 46, close to vertical), so a copied skin matrix keeps the ally's arm out
 * by that angle. P (per side, in model space) turns the ally's whole arm subtree about its shoulder so that
 * shoulder -> hand points like Cole's; the arm joints then take skin_cole * P. Rodrigues from the two unit
 * directions. */
static float g_armP[2][12];
static int g_arm_ok;
static void rot_between(const float u[3], const float v[3], float R[9])
{
    const float c = u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
    float a[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
    const float k = 1.0f / (1.0f + (c > -0.999f ? c : -0.999f));
    R[0] = c + a[0] * a[0] * k;        R[1] = a[0] * a[1] * k - a[2];  R[2] = a[0] * a[2] * k + a[1];
    R[3] = a[1] * a[0] * k + a[2];     R[4] = c + a[1] * a[1] * k;     R[5] = a[1] * a[2] * k - a[0];
    R[6] = a[2] * a[0] * k - a[1];     R[7] = a[2] * a[1] * k + a[0];  R[8] = c + a[2] * a[2] * k;
}
static void arm_fix(uint32_t ma)
{
    static const int sh_a[2] = { 15, 43 }, hd_a[2] = { 17, 45 }, sh_c[2] = { 41, 72 }, hd_c[2] = { 46, 77 };
    g_arm_ok = 0;
    const char* af = getenv("PS3RECOMP_COOP_P2_ARMFIX");
    if (af && af[0] == '0') return;
    for (int sd = 0; sd < 2; sd++) {
        float a0[3], a1[3], c0[3], c1[3], u[3], v[3], R[9];
        if (!bind_pos(ma, (uint32_t)sh_a[sd], a0) || !bind_pos(ma, (uint32_t)hd_a[sd], a1) || !bind_pos(g_cole_model, (uint32_t)sh_c[sd], c0) || !bind_pos(g_cole_model, (uint32_t)hd_c[sd], c1)) return;
        float lu = 0, lv = 0;
        for (int k = 0; k < 3; k++) { u[k] = a1[k] - a0[k]; v[k] = c1[k] - c0[k]; lu += u[k] * u[k]; lv += v[k] * v[k]; }
        lu = sqrtf(lu); lv = sqrtf(lv);
        if (lu < 1e-3f || lv < 1e-3f) return;
        for (int k = 0; k < 3; k++) { u[k] /= lu; v[k] /= lv; }
        rot_between(u, v, R);
        float* P = g_armP[sd];
        for (int y = 0; y < 3; y++) {
            for (int x = 0; x < 3; x++) P[4 * y + x] = R[3 * y + x];
            P[4 * y + 3] = a0[y] - (R[3 * y] * a0[0] + R[3 * y + 1] * a0[1] + R[3 * y + 2] * a0[2]);   /* about the shoulder */
        }
        fprintf(stderr, "[coop ally] arm %s: ally shoulder->hand (%.2f %.2f %.2f), Cole's (%.2f %.2f %.2f), turned %.0f deg\n", sd ? "R" : "L",
                (double)u[0], (double)u[1], (double)u[2], (double)v[0], (double)v[1], (double)v[2], (double)(acosf(fmaxf(-1.0f, fminf(1.0f, u[0] * v[0] + u[1] * v[1] + u[2] * v[2]))) * 57.2958f));
    }
    g_arm_ok = 1;
}
static uint32_t map_by_chain(uint32_t d, uint32_t pairs[][2])
{
    int ta[COLE_MAX_J], tc[COLE_MAX_J];
    const uint32_t ma = rd32(rd32(d + 0x190) + 0x614);
    if (g_ally_nj != 89 || g_cole_nj != 88 || !skin_tree(ma, 89, ta) || !skin_tree(g_cole_model, 88, tc)) { fprintf(stderr, "[coop ally] jmap chain: rigs of %u/%u joints or no parent table\n", g_ally_nj, g_cole_nj); return 0; }
    for (int j = 0; j < 89; j++) if (ta[j] != k_npc_tree[j]) { fprintf(stderr, "[coop ally] jmap chain: the ally's tree differs at joint %d (parent %d, NPC rig %d)\n", j, ta[j], k_npc_tree[j]); return 0; }
    for (int j = 0; j < 88; j++) if (tc[j] != k_cole_tree[j]) { fprintf(stderr, "[coop ally] jmap chain: Cole's tree differs at joint %d (parent %d, expected %d)\n", j, tc[j], k_cole_tree[j]); return 0; }
    uint32_t n = 0;
    g_nhead = 0;
    /* every joint takes the skin matrix of its counterpart after the update (coop_ally_frame): the two rigs'
     * joint frames do not share axes (copying world frames, the doppelganger's own way, folds the shoulders
     * and stretches the neck: runs/allyanim_zeke_134639_686024), skin matrices do not care. The head (no
     * counterpart) takes the chest's (Cole 38, what the ally's chest 12 takes): it rides the chest rigidly.
     * The arms get the T/A correction P (arm_fix). The doppelganger maps stay (by chain): they keep its
     * own pass sane but are overwritten. */
    /* all 174 skeleton nodes of the NPC rig (the pose buffer and the bind table hold every node, not only
     * the 89 named joints: the legs are nodes 150..160, ALLIES.md 11.1); Cole has 198 */
    const uint32_t an = node_count(ma), cn = node_count(g_cole_model);
    if (an < 174 || an > 255 || cn < 198) { fprintf(stderr, "[coop ally] jmap chain: %u / %u skeleton nodes (174+ / 198 expected)\n", an, cn); return 0; }
    g_ally_nodes = an; g_cole_nodes = cn;
    /* nodes past 89: the table where the rig is the 174-node one measured on Zeke/Kuo/Nix; on others (the
     * police rig has 179) a role from the bind position, levelled at the hips (node 1): legs (thigh, knee,
     * ankle, foot, toe by height and forward reach), head and face above the shoulders, hand sockets */
    float hip[3] = { 0, 0, 0 };
    bind_pos(ma, 1, hip);
    const float hz = hip[2] > 50.0f ? hip[2] : 118.0f;
    for (uint32_t j = 0; j < an; j++) {
        int cj = j < 174 ? k_npc_to_cole[j] : -1;
        if (an != 174 && j >= 89) {
            float p[3];
            cj = -1;
            if (bind_pos(ma, j, p)) {
                const float z = p[2] / hz, ay = fabsf(p[1]);
                const int r = p[1] < 0;
                if (z > 1.38f && ay < 25.0f) cj = 104;                                  /* head and face */
                else if (ay > 50.0f && z > 0.75f && z < 1.15f) cj = r ? 77 : 46;        /* hand sockets */
                else if (ay <= 7.0f && z > 0.70f && z < 0.92f) cj = 13;                 /* hips centre */
                else if (ay > 7.0f && ay < 30.0f) {
                    if (z > 0.70f && z < 0.92f) cj = r ? 24 : 14;                        /* thigh */
                    else if (z > 0.33f && z <= 0.70f) cj = r ? 25 : 15;                  /* knee */
                    else if (z > 0.04f && z <= 0.33f) cj = r ? 26 : 16;                  /* ankle */
                    else if (z <= 0.04f) cj = p[0] > 25.0f ? (r ? 28 : 18) : (r ? 27 : 17);   /* toe / foot */
                }
            }
        }
        const int side = ((j >= 15 && j <= 40) || cj == 46 || (an == 174 && (j == 163 || j == 164))) ? 0 : ((j >= 43 && j <= 68) || cj == 77 || (an == 174 && (j == 165 || j == 166))) ? 1 : -1;
        if (cj >= 0) {
            g_head[g_nhead].aj = j; g_head[g_nhead].cj = (uint32_t)cj; g_head[g_nhead].own = 0; g_head[g_nhead].side = side;
            if (!bind_pos(g_cole_model, g_head[g_nhead].cj, g_head[g_nhead].pb)) g_head[g_nhead].pb[0] = g_head[g_nhead].pb[1] = g_head[g_nhead].pb[2] = 0;
            g_nhead++;
        }
        if (j >= 89 || cj < 0 || cj >= 88) continue;   /* the doppelganger maps: named joints only */
        g_map_rigid[n] = 0; g_map_aj[n] = j; g_map_cj[n] = (uint32_t)cj;
        pairs[n][0] = g_ally_j[j]; pairs[n][1] = g_cole_j[cj]; n++;
    }
    arm_fix(ma);
    g_chain = 1;
    fprintf(stderr, "[coop ally] joint maps by chain: %u; %u joints take their counterpart's skin matrix\n", n, g_nhead);
    return n;
}

static uint32_t map_by_bind(uint32_t d, uint32_t pairs[][2])
{
    static float pc[COLE_MAX_J][3], pa[COLE_MAX_J][3];
    const uint32_t ma = rd32(rd32(d + 0x190) + 0x614);
    float hc = 0, ha = 0;
    for (uint32_t i = 0; i < g_cole_nj; i++) { if (!bind_pos(g_cole_model, i, pc[i])) return 0; if (pc[i][2] > hc) hc = pc[i][2]; }
    for (uint32_t j = 0; j < g_ally_nj; j++) { if (!bind_pos(ma, j, pa[j])) return 0; if (pa[j][2] > ha) ha = pa[j][2]; }
    /* level the rigs at joint 1 (0x7CFA, the pelvis in both: Cole 115.6, the NPC rigs 118.3 measured); the
     * tallest joints are helpers (Cole's reach 257) and level nothing */
    (void)hc; (void)ha;
    const float k = g_cole_nj > 1 && g_ally_nj > 1 && pa[1][2] > 10.0f && pc[1][2] > 10.0f ? pc[1][2] / pa[1][2] : 1.0f;
    uint32_t n = 0, same = 0, itop = 0; float worst = 0, ctop = -1e30f;
    for (uint32_t i = 0; i < g_cole_nj; i++) if (fabsf(pc[i][1]) < 8.0f && pc[i][2] > ctop) { ctop = pc[i][2]; itop = i; }
    for (uint32_t j = 0; j < g_ally_nj; j++) {
        uint32_t best = 0; float bd = 1e30f;
        for (uint32_t i = 0; i < g_cole_nj; i++) {
            const float dx = pc[i][0] - k * pa[j][0], dy = pc[i][1] - k * pa[j][1], dz = pc[i][2] - k * pa[j][2];
            float dd = dx * dx + dy * dy + dz * dz;
            if (g_cole_j[i] == g_ally_j[j]) dd -= 1.0f;
            if (dd < bd) { bd = dd; best = i; }
        }
        /* above Cole's body rig (its head is no joint of it: the top is the neck at ~135) the ally's head and
         * face joints ride the top centre joint, rigidly */
        g_map_rigid[n] = 0;
        if (k * pa[j][2] > ctop + 8.0f) { best = itop; bd = 0; g_map_rigid[n] = 1; }
        g_map_aj[n] = j; g_map_cj[n] = best;
        if (g_map_rigid[n] && g_head_free) continue;   /* PS3RECOMP_COOP_P2_HEAD=free: head joints unmapped */
        pairs[n][0] = g_ally_j[j]; pairs[n][1] = g_cole_j[best]; n++;
        if (g_cole_j[best] == g_ally_j[j]) same++;
        if (bd > worst) worst = bd;
        fprintf(stderr, "[coop ally] jmap ally %2u %5X (%6.1f %6.1f %6.1f) <- cole %2u %5X (%6.1f %6.1f %6.1f) d %.1f\n", j, g_ally_j[j],
                (double)(k * pa[j][0]), (double)(k * pa[j][1]), (double)(k * pa[j][2]), best, g_cole_j[best],
                (double)pc[best][0], (double)pc[best][1], (double)pc[best][2], (double)sqrtf(bd > 0 ? bd : 0));
    }
    fprintf(stderr, "[coop ally] joint maps by bind position: %u (%u by the same name), scale %.3f, worst %.1f\n", n, same, (double)k, (double)sqrtf(worst > 0 ? worst : 0));
    return n;
}


/* Cole's kit on the clone: the plain CSo objects (vtable 0x8E5730) of the clone's container ([[cl+0x18]+0x1C]:
 * +0x24 list, +0x28 count) that hang under the clone (parent chain +0x1C). Measured on cole_default: five
 * children of the clone (glob keys 0x8508 x2, 0x96C4, 0x96C7, 0x96C8) and the Amp, one level down (key
 * 0x8C45, parent 0x...2170, a CSo with no globs): hiding the children alone left the Amp on the back.
 * CSwoosh trails (also CSo children) stay: they only draw while a power swings. */
#define VT_CSO 0x8E5730u
static int under(uint32_t o, uint32_t anc)
{
    for (int i = 0; i < 8 && ok(o, 0x20); i++) { o = rd32(o + 0x1C); if (o == anc) return 1; }
    return 0;
}
static void hide_kit(ppu_context* c, uint32_t cl)
{
    const uint32_t C = rd32(rd32(cl + 0x18) + 0x1C), L = ok(C, 0x30) ? rd32(C + 0x24) : 0, N = ok(C, 0x30) ? rd32(C + 0x28) : 0;
    int hid = 0;
    for (uint32_t i = 0; i < N && i < 4096 && ok(L, 4 * N); i++) {
        const uint32_t o = rd32(L + 4 * i);
        if (!ok(o, 0x200) || rd32(o) != VT_CSO || !under(o, cl)) continue;
        if (hide_body(c, o) > 0) hid++;
    }
    fprintf(stderr, "[coop ally] Cole's kit on the clone: %d object(s) hidden (container 0x%08X, %u objects)\n", hid, C, N);
}


/* Some NPC models come with every glob group hidden (police, first_thug: the NPC picks an outfit later by
 * script). Measured: on those the body drew nothing. Log the groups and, when none is shown, ADD_GEOM
 * (func_0030BAA4) one entry per group key so something draws (ALLIES.md 11.3). */
static void show_body(ppu_context* c, uint32_t o)
{
    const uint32_t ro = rd32(o + 0x128);
    if (!ok(ro, 0x60)) return;
    const uint32_t g = rd32(ro + 0x30), ents = rd32(ro + 0x54), n = ok(g, 8) ? rd32(g + 4) : 0;
    if (!n || n > 512 || !ok(ents, 16 * n)) return;
    uint32_t shown = 0;
    for (uint32_t i = 0; i < n; i++) if (!(vm_base[ents + 16 * i] & 8)) shown++;
    fprintf(stderr, "[coop ally] body globs: %u entries, %u shown:", n, shown);
    for (uint32_t i = 0; i < n && i < 80; i++) { const uint32_t p = rd32(ents + 16 * i + 4) & ~0xFu; fprintf(stderr, " %X/%02X/%08X%08X", ok(p, 4) ? rd32(p) : 0, vm_base[ents + 16 * i], rd32(ents + 16 * i + 8), rd32(ents + 16 * i + 12)); }
    fprintf(stderr, " | ro+58 %02X %02X\n", vm_base[ro + 0x58], vm_base[ro + 0x59]);
    /* police / first_thug: groups of consecutive keys all hidden (7D7D..7D80 heads, 8B6E..8B75 ...): the NPC's
     * outfit picks one of each and nothing here does. Emulation: ADD_GEOM the first key of every run of
     * consecutive hidden keys (a run is broken by a gap > 1 or a key with an entry already shown) */
    uint32_t keys[128]; int nk = 0;
    uint32_t hk[256]; int nh = 0;
    for (uint32_t i = 0; i < n && nh < 256; i++) {
        const uint32_t p = rd32(ents + 16 * i + 4) & ~0xFu;
        if (!ok(p, 4)) continue;
        const uint32_t k = rd32(p);
        int vis = 0, seen = 0;
        for (uint32_t j = 0; j < n; j++) { const uint32_t q = rd32(ents + 16 * j + 4) & ~0xFu; if (ok(q, 4) && rd32(q) == k && !(vm_base[ents + 16 * j] & 8)) vis = 1; }
        for (int j = 0; j < nh; j++) if (hk[j] == k) seen = 1;
        if (!vis && !seen) hk[nh++] = k;
    }
    for (int i = 1; i < nh; i++) for (int j = i; j > 0 && hk[j - 1] > hk[j]; j--) { const uint32_t t = hk[j]; hk[j] = hk[j - 1]; hk[j - 1] = t; }
    for (int i = 0; i < nh && nk < 128; i++) if (i == 0 || hk[i] != hk[i - 1] + 1) keys[nk++] = hk[i];
    if (!nk) return;
    for (int j = 0; j < nk; j++) call(c, 0x0030BAA4u, o, keys[j], 0);
    shown = 0; for (uint32_t i = 0; i < n; i++) if (!(vm_base[ents + 16 * i] & 8)) shown++;
    fprintf(stderr, "[coop ally] body globs: %d runs of hidden groups, ADD_GEOM on the first of each:", nk);
    for (int j = 0; j < nk; j++) fprintf(stderr, " %X", keys[j]);
    fprintf(stderr, " -> %u shown\n", shown);
}

static uint32_t dop_attach(ppu_context* c, uint32_t cl)
{
    if (!ok(g_ally_rec, REC_SIZE) || rd32(g_ally_rec) != TYPE_NPC) { fprintf(stderr, "[coop ally] dop: the ally record 0x%08X went away\n", g_ally_rec); return 0; }
    memcpy(vm_base + DOP_REC, vm_base + g_ally_rec, DOP_SO_SIZE);
    wr32(DOP_REC, TYPE_DOP);
    wr32(DOP_REC + 0x0C, 0x10000u);                          /* reference count: never dropped to 0 */
    /* the placement func_001B2494 reads for these types: +0x40 scale (1 1 1 in the NPC record), +0x50 a
     * quaternion (0 0 0 1), +0x60 the position (0): the body sits at its parent's origin as it comes */
    fprintf(stderr, "[coop ally] dop record: placement +40 %.2f %.2f %.2f | +50 %.2f %.2f %.2f %.2f | +60 %.2f %.2f %.2f\n",
            (double)rdf(DOP_REC + 0x40), (double)rdf(DOP_REC + 0x44), (double)rdf(DOP_REC + 0x48),
            (double)rdf(DOP_REC + 0x50), (double)rdf(DOP_REC + 0x54), (double)rdf(DOP_REC + 0x58), (double)rdf(DOP_REC + 0x5C),
            (double)rdf(DOP_REC + 0x60), (double)rdf(DOP_REC + 0x64), (double)rdf(DOP_REC + 0x68));
    /* func_001B2494(record, proxy file, parent): the clone is the parent, so the body moves with it */
    const uint32_t d = call(c, 0x001B2494u, DOP_REC, rd32(cl + 0x18), cl);
    if (!ok(d, 0x1CF0) || rd32(d) != VT_DOP) { fprintf(stderr, "[coop ally] dop: spawn gave 0x%08X vt 0x%08X\n", d, ok(d, 4) ? rd32(d) : 0); return 0; }
    if (rd32(d + 0x2B0) != d + 0x2C0 || rd32(d + 0x2B4) != 0) { fprintf(stderr, "[coop ally] dop: joint map vector at +0x2B0 not as measured (0x%08X n %u)\n", rd32(d + 0x2B0), rd32(d + 0x2B4)); call(c, 0x001B1AC8u, d, 0, 0); return 0; }
    if (getenv("PS3RECOMP_COOP_P2_NOWRAP")) { hide_body(c, cl); fprintf(stderr, "[coop ally] dop 0x%08X spawned, not wrapped (NOWRAP)\n", d); return d; }
    memset(vm_base + DOP_MAPS, 0, COLE_MAX_J * DOP_MAP_SZ);
    wr32(d + 0x2B0, DOP_MAPS);
    /* ADD_JOINT_MAP (0x4E2B48): args [0] target joint, [1] source joint; mask 3 = both given, the three
     * vectors take their defaults (0, 0, 1 1 1 1). The two rigs share joint names but not what they are
     * (ALLIES.md 10.3: the NPC rig's 0x7CFB sits at the hips, Cole's at the root), so each ally joint takes
     * the Cole joint whose bind position is nearest (both rigs scaled to the same height) */
    static uint32_t pairs[COLE_MAX_J + 1][2]; uint32_t np = 0;
    if (g_map_by_name) {
        for (uint32_t i = 0; i < g_cole_nj; i++) { pairs[np][0] = g_cole_j[i]; pairs[np][1] = g_cole_j[i]; np++; }
        if (g_ally_x && g_cole_nj > 6) { pairs[np][0] = g_ally_x; pairs[np][1] = g_cole_j[g_dop_xsrc]; np++; }
    } else {
        g_chain = 0;
        const char* jm = getenv("PS3RECOMP_COOP_P2_JMAP");
        if (!(jm && !strcasecmp(jm, "bind"))) np = map_by_chain(d, pairs);
        if (!np) np = map_by_bind(d, pairs);
    }
    for (uint32_t i = 0; i < np; i++) {
        memset(vm_base + DOP_ARGS, 0, 0x40);
        wr32(DOP_ARGS, pairs[i][0]); wr32(DOP_ARGS + 4, pairs[i][1]);
        call(c, 0x004E2B48u, d, DOP_ARGS, 3);
    }
    const uint32_t nm = rd32(d + 0x2B4);
    /* WRAP (0x4E42B8): [0] the object, [1] paradigm (-1 = none); resolves each map's source on [obj+0x14]'s rig */
    memset(vm_base + DOP_ARGS, 0, 0x40);
    wr32(DOP_ARGS, cl); wr32(DOP_ARGS + 4, 0xFFFFFFFFu);
    call(c, 0x004E42B8u, d, DOP_ARGS, 3);
    /* ADD_JOINT_MAP and WRAP store func_0030CB80's answer, a jntid (joint index + 1000), at map +0x60 / +0x64,
     * but vf33 indexes the joint matrix buffers with them as plain indices (48 B per joint on the source,
     * 64 B into +0xF8 on its own): left as they are, it reads and writes 48..64 KB past the buffers. */
    uint32_t src_ok = 0;
    for (uint32_t i = 0; i < nm && i < COLE_MAX_J; i++) {
        const uint32_t m = DOP_MAPS + DOP_MAP_SZ * i;
        for (uint32_t o = 0x60; o <= 0x64; o += 4) { const int32_t v = (int32_t)rd32(m + o); if (v >= 1000) wr32(m + o, (uint32_t)(v - 1000)); }
        if ((int32_t)rd32(m + 0x64) >= 0) src_ok++;
    }
    if (nm) fprintf(stderr, "[coop ally] dop map 0: target %d source %d (after jntid -> index)\n", (int)rd32(DOP_MAPS + 0x60), (int)rd32(DOP_MAPS + 0x64));
    if (nm) { fprintf(stderr, "[coop ally] dop map 0 matrix:"); for (uint32_t k = 0x10; k < 0x50; k += 4) fprintf(stderr, " %.2f", (double)rdf(DOP_MAPS + k)); fprintf(stderr, "\n"); }
    /* the head and face joints (no Cole joint near them) ride the neck rigidly: their map matrix (row
     * vectors, +0x10/+0x20/+0x30 the axes, +0x40 the translation, as ADD_JOINT_MAP lays it out) becomes
     * O = B_cole * B_ally^-1 (B = the bind table's world->joint), so the body's joint keeps its bind offset
     * from the neck instead of taking the neck's frame */
    uint32_t nrig = 0;
    if (getenv("PS3RECOMP_COOP_P2_MAPTEST")) {
        /* probe: the rigid maps get identity + translation (10,20,30); dop_log prints what +0xF8 becomes */
        for (uint32_t i = 0; i < nm; i++) if (g_map_rigid[i]) { const uint32_t m = DOP_MAPS + DOP_MAP_SZ * i; wrf(m + 0x40, 10.0f); wrf(m + 0x44, 20.0f); wrf(m + 0x48, 30.0f); if (!g_maptest) g_maptest = i + 1; }
    } else if (g_chain) {
        nrig = g_nhead;   /* map_by_chain set the head list */
    } else if (!g_map_by_name && nm == np) {
        /* the head and face joints ride the neck rigidly. vf33 applies a map's matrix after the source
         * joint, in world space (probe: +0x40 = (10,20,30) moved the target by exactly that, unrotated):
         * target = source * M, row vectors (+0x10/+0x20/+0x30 axes, +0x40 translation). A rigid offset O
         * (ally joint -> Cole joint, from the binds: O = B_cole * B_ally^-1 in column form) needs
         * target = O * source, so M = source^-1 * O * source, rewritten every frame (dop_rigid_tick) */
        const uint32_t ma = rd32(rd32(d + 0x190) + 0x614);
        g_nrigid = 0;
        for (uint32_t i = 0; i < nm && g_nrigid < 64; i++) {
            if (!g_map_rigid[i]) continue;
            float bc[12], ba[12], wa[12], o[12];
            rd34(g_cole_model, g_map_cj[i], bc); rd34(ma, g_map_aj[i], ba);
            if (!inv34(ba, wa)) continue;
            mul34(bc, wa, o);
            float* r = g_rigid[g_nrigid].o;   /* row form: O^T */
            for (int y = 0; y < 3; y++) { for (int x = 0; x < 3; x++) r[4 * y + x] = o[4 * x + y]; r[4 * y + 3] = 0; }
            r[12] = o[3]; r[13] = o[7]; r[14] = o[11]; r[15] = 1;
            g_rigid[g_nrigid].map = i; g_rigid[g_nrigid].have = 0;
            g_nrigid++;
        }
        nrig = g_nrigid;
        if (g_rig_mode < 0) { const char* v = getenv("PS3RECOMP_COOP_P2_RIGLAG"); g_rig_mode = v ? atoi(v) : -3; }
        if (g_rig_mode == -3) {
            /* default: the head joints' final skin matrices are copied from Cole's neck after the update, in
             * coop_ally_frame (render driver): no frame lag, nothing in the model touched */
            g_nhead = 0;
            /* which joints: the trunk (|y| < 30 in the ally's bind: hips, spine, neck, head, face, feet) by
             * default; arms keep the frame copy (the ally binds them in T, Cole in A: a copied skin matrix would
             * hold them out). PS3RECOMP_COOP_P2_SKIN=all|head */
            const char* sk = getenv("PS3RECOMP_COOP_P2_SKIN");
            const int all = sk && !strcasecmp(sk, "all"), headonly = sk && !strcasecmp(sk, "head");
            for (uint32_t i = 0; i < nm && g_nhead < 128; i++) {
                float pa[3];
                const int trunk = bind_pos(ma, g_map_aj[i], pa) && fabsf(pa[1]) < 30.0f;
                if (!(all || (headonly ? g_map_rigid[i] : (trunk || g_map_rigid[i])))) continue;
                g_head[g_nhead].aj = g_map_aj[i]; g_head[g_nhead].cj = g_map_cj[i]; g_head[g_nhead].own = 0; g_head[g_nhead].side = -1; g_nhead++;
            }
            fprintf(stderr, "[coop ally] %u joints take Cole's skin matrix after the update (%s)\n", g_nhead, all ? "all" : headonly ? "head" : "trunk + head");
            g_nrigid = 0;
        } else if (g_rig_mode == -2) {
            /* default: no per-frame matrix (the world-space map lags the source by a frame or two, measured
             * 20..70 cm at a run). Instead each head joint's inverse bind in the ally's own model becomes the
             * Cole joint's: its vertices then take exactly the skin matrix of Cole's neck (target = neck
             * world, skin = neck world * B_cole). Saved here, put back by dop_drop. */
            const uint32_t tab = rd32(rd32(ma + 0x14) + 0x24), ctab = rd32(rd32(g_cole_model + 0x14) + 0x24);
            g_bind_tab = tab; g_nbind = 0;
            for (uint32_t r = 0; r < g_nrigid && g_nbind < 64; r++) {
                const uint32_t aj = g_map_aj[g_rigid[r].map], cj = g_map_cj[g_rigid[r].map];
                g_bind_save[g_nbind].j = aj; memcpy(g_bind_save[g_nbind].m, vm_base + tab + 48 * aj, 48); g_nbind++;
                memcpy(vm_base + tab + 48 * aj, vm_base + ctab + 48 * cj, 48);
            }
            g_nrigid = 0;   /* nothing to do per frame */
        }
    }
    fprintf(stderr, "[coop ally] %u head joints on the neck with their bind offset%s\n", nrig, g_rigid_off ? " (off: PS3RECOMP_COOP_P2_RIGID)" : "");
    fprintf(stderr, "[coop ally] doppelganger 0x%08X (%s body, parent clone 0x%08X): %u joint maps of %u, %u with a source; wrapped 0x%08X; model inst 0x%08X\n",
            d, g_def->pack, cl, nm, g_cole_nj, src_ok, rd32(d + 0x1CD0), rd32(d + 0x190));
    if (rd32(d + 0x1CD0) != cl || !nm) { wr32(d + 0x2B4, 0); wr32(d + 0x2B0, d + 0x2C0); call(c, 0x001B1AC8u, d, 0, 0); fprintf(stderr, "[coop ally] dop: not wrapped, unspawned\n"); return 0; }
    hide_body(c, cl);
    hide_kit(c, cl);
    show_body(c, d);
    { const char* dp = getenv("PS3RECOMP_COOP_P2_DICTDUMP");
      if (dp) {   /* the animation dictionaries of both records ([[rec+0x24]], +0x24 entries {key, cell}, +0x28 count) */
          const uint32_t rr[2] = { g_ally_rec, rd32(cl + 0x14) };
          for (int w = 0; w < 2; w++) {
              char fn[512]; snprintf(fn, sizeof fn, "%s/dict_%s.txt", dp, w ? "cole" : "ally");
              FILE* f = fopen(fn, "w"); if (!f) continue;
              const uint32_t dh = rd32(rr[w] + 0x24), dict = ok(dh, 4) ? rd32(dh) : 0;
              const uint32_t ents = ok(dict, 0x30) ? rd32(dict + 0x24) : 0, n = ok(dict, 0x30) ? rd32(dict + 0x28) : 0;
              fprintf(f, "dict 0x%08X entries 0x%08X n %u\n", dict, ents, n);
              for (uint32_t i = 0; i < n && i < 4096 && ok(ents, 8 * n); i++) {
                  const uint32_t key = rd32(ents + 8 * i), cell = rd32(ents + 8 * i + 4), r = ok(cell, 4) ? rd32(cell) : 0;
                  fprintf(f, "%u key 0x%X rec 0x%08X type 0x%X", i, key, r, ok(r, 4) ? rd32(r) : 0);
                  if (ok(r, 0x100)) { fprintf(f, " |"); for (uint32_t k = 0; k < 0x100; k += 4) fprintf(f, " %08X", rd32(r + k)); }
                  fprintf(f, "\n");
              }
              fclose(f);
              fprintf(stderr, "[coop ally] dictionary dump %s: %u entries\n", fn, n);
          }
      } }
    { const char* dp = getenv("PS3RECOMP_COOP_P2_SKELDUMP");
      if (dp) {   /* the skeleton block of both models, raw, for offline reading (ALLIES.md 10.9) */
          const uint32_t mm[2] = { rd32(rd32(d + 0x190) + 0x614), g_cole_model };
          for (int w = 0; w < 2; w++) {
              char fn[512]; snprintf(fn, sizeof fn, "%s/skel_%s.bin", dp, w ? "cole" : "ally");
              FILE* f = fopen(fn, "wb");
              if (!f) continue;
              const uint32_t sk = rd32(mm[w] + 0x14);
              fwrite(vm_base + mm[w], 1, 0x40, f);   /* model header */
              if (ok(sk, 0x8000)) fwrite(vm_base + sk, 1, 0x8000, f);
              fclose(f);
              /* the model's parts (+0x8 array, +0xC count): 0x200 B of each record */
              snprintf(fn, sizeof fn, "%s/parts_%s.bin", dp, w ? "cole" : "ally");
              f = fopen(fn, "wb");
              if (f) {
                  const uint32_t pa = rd32(mm[w] + 8), pn = rd32(mm[w] + 0xC);
                  for (uint32_t i = 0; i < pn && i < 64 && ok(pa, 4 * pn); i++) {
                      const uint32_t cell = rd32(pa + 4 * i), rec = ok(cell, 4) ? rd32(cell) : 0;
                      uint8_t z[0x400]; memset(z, 0, sizeof z);
                      if (ok(rec, 0x400)) memcpy(z, vm_base + rec, 0x400);
                      uint32_t hdr[2] = { __builtin_bswap32(cell), __builtin_bswap32(rec) };
                      fwrite(hdr, 1, 8, f); fwrite(z, 1, sizeof z, f);
                  }
                  fclose(f);
              }
              fprintf(stderr, "[coop ally] skeleton dump %s: model 0x%08X block 0x%08X\n", fn, mm[w], sk);
          }
      } }
    return d;
}


/* ---- PS3RECOMP_COOP_P2_ANIM=native (ALLIES.md 11.2): the ally's own NPC clips while P2 is on the ground ----
 * Three animations from the ally's dictionary ([[record+0x24]]: +0x24 sorted {key, cell} pairs, +0x28 count;
 * func_0029F650 looks one up) are made on the body with func_0030BF40(owner, 0x324, key, dict), the way
 * CAnimSkill::vf5 does: an idle (CAnimIdle) and two locomotion blends (CAnimBlendStrafe, five directional
 * clips each; the float at record +0x78 reads as the clip set's speed in cm/s). Each frame their ALPHA
 * (set_ALPHA 0x6AC0A4) follows the clone's ground speed and the walk/run MASTER_SPEED (0x1FE34) the ratio to
 * the set's speed. In the air or anywhere the clone leaves the ground (climb, hang, grind, glide) the alphas
 * drop to 0 and the pose copy runs again. */
static int g_anim_native = -1;
static uint32_t g_nat[3], g_nat_key[3] = { 0x898Au, 0x8100u, 0x80CEu };
static float g_nat_speed[3] = { 0.0f, 150.0f, 600.0f };
static int g_nat_on;            /* the native clips drive the body (fully or in a fade) */
static uint32_t g_melee_mask = 0x40u, g_melee_until;   /* SQUARE in the game's pad word (measured: CROSS 0x20, SQUARE 0x40, TRIANGLE 0x10, CIRCLE 0x80, R1 0x400) */   /* see nat_tick */
static uint32_t g_xfade_ms = 120;   /* PS3RECOMP_COOP_P2_XFADE_MS: native <-> copy crossfade */
static uint32_t g_nat_frame, g_nat_ms, g_nat_logs, g_nat_maps;
static float g_nat_px, g_nat_py, g_nat_v;
static uint32_t ally_dict(void)
{
    const uint32_t dh = ok(g_ally_rec, 0x30) ? rd32(g_ally_rec + 0x24) : 0;
    return ok(dh, 4) ? rd32(dh) : 0;
}
static uint32_t dict_rec(uint32_t dict, uint32_t key)
{
    const uint32_t ents = ok(dict, 0x30) ? rd32(dict + 0x24) : 0, n = ok(dict, 0x30) ? rd32(dict + 0x28) : 0;
    for (uint32_t i = 0; i < n && i < 8192 && ok(ents, 8 * n); i++)
        if (rd32(ents + 8 * i) == key) { const uint32_t cell = rd32(ents + 8 * i + 4); return ok(cell, 4) ? rd32(cell) : 0; }
    return 0;
}
static void callf(ppu_context* c, uint32_t fn, uint32_t a, float f)
{
    ppu_context saved = *c;
    c->gpr[3] = a; c->fpr[1] = f;
    coop_call_addr(c, fn);
    *c = saved;
}
static void nat_attach(ppu_context* c, uint32_t d)
{
    if (g_anim_native < 0) {
        const char* v = getenv("PS3RECOMP_COOP_P2_ANIM");
        g_anim_native = v && !strcasecmp(v, "native");
        const char* mm = getenv("PS3RECOMP_COOP_P2_MELEE_MASK"); if (mm) g_melee_mask = (uint32_t)strtoul(mm, NULL, 0);
        const char* xf = getenv("PS3RECOMP_COOP_P2_XFADE_MS"); if (xf && atoi(xf) >= 0 && atoi(xf) <= 2000) g_xfade_ms = (uint32_t)atoi(xf);
        if (!g_xfade_ms) g_xfade_ms = 1;
        const char* k = getenv("PS3RECOMP_COOP_P2_NATKEYS");   /* idle,walk,run in hex */
        if (k) sscanf(k, "%x,%x,%x", &g_nat_key[0], &g_nat_key[1], &g_nat_key[2]);
    }
    memset(g_nat, 0, sizeof g_nat); g_nat_on = 0; g_nat_logs = 0;
    if (!g_anim_native) return;
    const uint32_t dict = ally_dict();
    /* keys missing in this dictionary (other characters): idle = its CAnimIdle (0x327), walk / run = the
     * CAnimBlendStrafe (0x328) whose set speed (+0x78) is nearest 150 / 650 cm/s */
    if (!getenv("PS3RECOMP_COOP_P2_NATKEYS")) {
        const uint32_t ents = ok(dict, 0x30) ? rd32(dict + 0x24) : 0, n = ok(dict, 0x30) ? rd32(dict + 0x28) : 0;
        float bw = 1e9f, br = 1e9f; uint32_t ki = 0, kw = 0, kr = 0;
        for (uint32_t i = 0; i < n && i < 8192 && ok(ents, 8 * n); i++) {
            const uint32_t cell = rd32(ents + 8 * i + 4), r = ok(cell, 4) ? rd32(cell) : 0;
            if (!ok(r, 0x80)) continue;
            if (rd32(r) == 0x327u && !ki) ki = rd32(ents + 8 * i);
            if (rd32(r) == 0x328u) {
                const float sp = rdf(r + 0x78);
                if (!(sp > 10.0f && sp < 2000.0f)) continue;
                if (fabsf(sp - 150.0f) < bw) { bw = fabsf(sp - 150.0f); kw = rd32(ents + 8 * i); }
                if (fabsf(sp - 650.0f) < br) { br = fabsf(sp - 650.0f); kr = rd32(ents + 8 * i); }
            }
        }
        if (!dict_rec(dict, g_nat_key[0]) && ki) g_nat_key[0] = ki;
        if (!dict_rec(dict, g_nat_key[1]) && kw) g_nat_key[1] = kw;
        if (!dict_rec(dict, g_nat_key[2]) && kr) g_nat_key[2] = kr;
    }
    for (int i = 0; i < 3; i++) {
        const uint32_t r = dict_rec(dict, g_nat_key[i]);
        if (!ok(r, 0x80)) { fprintf(stderr, "[coop ally] native: key 0x%X not in the dictionary 0x%08X\n", g_nat_key[i], dict); continue; }
        if (i) { const float sp = rdf(r + 0x78); if (sp > 10.0f && sp < 2000.0f) g_nat_speed[i] = sp; }
        g_nat[i] = call6(c, 0x0030BF40u, d, 0x324u, g_nat_key[i], dict, 0, 0);
        if (g_nat[i] == 0xFFFFFFFFu) g_nat[i] = 0;
        fprintf(stderr, "[coop ally] native: key 0x%X record 0x%08X type 0x%X speed %.0f -> animation 0x%08X vt 0x%08X\n",
                g_nat_key[i], r, rd32(r), (double)g_nat_speed[i], g_nat[i], ok(g_nat[i], 4) ? rd32(g_nat[i]) : 0);
    }
}
/* once a game frame */
static float g_xw = 1.0f;          /* weight of the pose copy (1 = copy only, 0 = native only) */
static float g_nat_a[3];           /* the alphas last used on the ground, held through a fade out */
static float g_nat_side;           /* |sin| of the angle between the clone's facing and its velocity */
static void nat_tick(ppu_context* c, uint32_t cl)
{
    if (!g_anim_native || !g_dop) return;
    const uint32_t fr = rd32(0x9BFC74u);
    if (fr == g_nat_frame) return;
    g_nat_frame = fr;
    const uint32_t now = ms_now();
    const float x = rdf(cl + 0x90), y = rdf(cl + 0x94);
    float dt = 0.0f, vx = 0.0f, vy = 0.0f;
    if (g_nat_ms && now > g_nat_ms) {
        dt = (float)(now - g_nat_ms) / 1000.0f;
        vx = (x - g_nat_px) / (dt > 0.001f ? dt : 0.001f); vy = (y - g_nat_py) / (dt > 0.001f ? dt : 0.001f);
        const float v = sqrtf(vx * vx + vy * vy);
        g_nat_v = g_nat_v * 0.7f + (v < 3000.0f ? v : 0.0f) * 0.3f;   /* light smoothing */
    }
    g_nat_px = x; g_nat_py = y; g_nat_ms = now;
    /* facing: the clone's world matrix first row (+0xB0, forward axis x, scaled by ROOT_SCALE) */
    { const float fx = rdf(cl + 0xB0), fy = rdf(cl + 0xB4), fl = sqrtf(fx * fx + fy * fy), vl = sqrtf(vx * vx + vy * vy);
      if (fl > 0.1f && vl > 60.0f) { const float cs = (fx * vx + fy * vy) / (fl * vl); g_nat_side = g_nat_side * 0.7f + (cs < 0.7f ? 1.0f : 0.0f) * 0.3f; }
      else if (vl <= 60.0f) g_nat_side *= 0.7f; }
    const int grounded = rd32(cl + 0x390) != 0;
    /* melee: the NPC dictionary has no CAnimMelee (ALLIES.md 12.2), so a punch plays through the pose copy:
     * P2's melee button in the game's pad word (pad 1 +0x1C, mask PS3RECOMP_COOP_P2_MELEE_MASK) holds the
     * copy for 900 ms */
    { const uint32_t pw = rd32(0xA05F60u + 0x1C);
      static uint32_t prev_pw;
      if (getenv("PS3RECOMP_COOP_P2_NATPROBE") && pw != prev_pw) fprintf(stderr, "[coop ally] natprobe pad1 word 0x%08X\n", pw);
      prev_pw = pw;
      if (pw & g_melee_mask) g_melee_until = now + 900u; }
    const int melee = (int32_t)(g_melee_until - now) > 0;
    /* the strafe sets would need a direction the NPC code feeds (not found, ALLIES.md 12.1): moving more
     * than 45 deg off the facing (aiming, strafing) goes to the pose copy too */
    static int strafing;
    if (g_nat_side > 0.6f) strafing = 1; else if (g_nat_side < 0.3f) strafing = 0;   /* hysteresis */
    const int on = grounded && !strafing && !melee && g_nat[0] && g_nat[1] && g_nat[2];
    float a[3] = { 0, 0, 0 };
    if (on) {
        const float v = g_nat_v, vw = g_nat_speed[1], vr = g_nat_speed[2];
        if (v <= vw) { a[1] = v / vw; a[0] = 1.0f - a[1]; }
        else if (v < vr) { a[2] = (v - vw) / (vr - vw); a[1] = 1.0f - a[2]; }
        else a[2] = 1.0f;
        if (a[1] > 0.0f) callf(c, 0x0001FE34u, g_nat[1], fmaxf(0.5f, fminf(2.0f, v / vw)));
        if (a[2] > 0.0f) callf(c, 0x0001FE34u, g_nat[2], fmaxf(0.5f, fminf(2.0f, v / vr)));
        memcpy(g_nat_a, a, sizeof a);
    }
    /* crossfade: g_xw walks to its target in g_xfade_ms; while it is between, the native clips keep their
     * last ground weights and coop_ally_frame mixes the copied matrices into the clips' pose */
    const float tgt = on ? 0.0f : 1.0f, step = dt > 0.0f ? dt * 1000.0f / (float)g_xfade_ms : 1.0f;
    if (g_xw < tgt) g_xw = fminf(tgt, g_xw + step); else if (g_xw > tgt) g_xw = fmaxf(tgt, g_xw - step);
    if (!on && g_xw < 1.0f) memcpy(a, g_nat_a, sizeof a);
    for (int i = 0; i < 3; i++) if (ok(g_nat[i], 0x190)) callf(c, 0x006AC0A4u, g_nat[i], a[i]);
    const int maps_on = g_xw >= 1.0f;   /* the doppelganger's own copy only when the copy is all there is */
    if (!maps_on && !g_nat_on) { g_nat_maps = rd32(g_dop + 0x2B4); wr32(g_dop + 0x2B4, 0); g_nat_on = 1; }
    else if (maps_on && g_nat_on) { wr32(g_dop + 0x2B4, g_nat_maps); g_nat_on = 0; }
    static int last_on = -1;
    if (on != last_on) {
        if (g_nat_logs++ < 60) fprintf(stderr, "[coop ally] native %s (speed %.0f cm/s, %s, side %.2f) fade %u ms\n", on ? "on" : "off: pose copy", (double)g_nat_v, grounded ? "grounded" : "no ground", (double)g_nat_side, g_xfade_ms);
        last_on = on;
    }
    if (getenv("PS3RECOMP_COOP_P2_NATPROBE") && on) {
        /* probe: the words of the walk/run strafe animations that changed since the last sample (500 ms) */
        static uint8_t prev[2][0x1A0]; static uint32_t pms;
        if (now - pms > 500u) {
            pms = now;
            for (int i = 1; i < 3; i++) {
                if (!ok(g_nat[i], 0x1A0)) continue;
                fprintf(stderr, "[coop ally] natprobe %s v %.0f heading(clone +0xB0 row0) %.2f %.2f:", i == 1 ? "walk" : "run", (double)g_nat_v, (double)rdf(cl + 0xB0), (double)rdf(cl + 0xB4));
                for (uint32_t o = 0x20; o < 0x1A0; o += 4) if (memcmp(prev[i - 1] + o, vm_base + g_nat[i] + o, 4)) fprintf(stderr, " +%X=%08X(%.3f)", o, rd32(g_nat[i] + o), (double)rdf(g_nat[i] + o));
                { const uint32_t st = rd32(g_nat[i] + 0x8C); fprintf(stderr, " | state 0x%08X:", st);
                  for (uint32_t o = 0; o < 0x80 && ok(st, 0x80); o += 4) fprintf(stderr, " %.3f", (double)rdf(st + o)); }
                fprintf(stderr, "\n");
                memcpy(prev[i - 1], vm_base + g_nat[i], 0x1A0);
            }
        }
    }
    static uint32_t last_log;
    if (on && now - last_log > 1000u && g_nat_logs < 60) { last_log = now; g_nat_logs++; fprintf(stderr, "[coop ally] native: v %.0f alpha idle %.2f walk %.2f run %.2f\n", (double)g_nat_v, (double)a[0], (double)a[1], (double)a[2]); }
}

static void dop_log(uint32_t cl)
{
    const uint32_t d = g_dop;
    fprintf(stderr, "[coop ally] dop live: clone (%.0f,%.0f,%.0f) body (%.0f,%.0f,%.0f) wrapped 0x%08X slot %d/%d parent 0x%08X\n",
            (double)rdf(cl + 0x90), (double)rdf(cl + 0x94), (double)rdf(cl + 0x98),
            (double)rdf(d + 0x90), (double)rdf(d + 0x94), (double)rdf(d + 0x98),
            rd32(d + 0x1CD0), (int)(int8_t)vm_base[cl + 0x11E], (int)(int8_t)vm_base[d + 0x11E], rd32(d + 0x1C));
    if (g_nrigid && getenv("PS3RECOMP_COOP_P2_RIGLOG")) {
        /* the first rigid map: where the body's joint is against O * S, S from the clone's +0xF8 and from its
         * pose buffer (skin * bind^-1) */
        const uint32_t m = DOP_MAPS + DOP_MAP_SZ * g_rigid[0].map, di = rd32(m + 0x60), si = rd32(m + 0x64);
        float S[16], E[16], D[16];
        rd44(rd32(cl + 0xF8) + 64 + 64 * si, S); mul44(g_rigid[0].o, S, E); rd44(rd32(d + 0xF8) + 64 + 64 * di, D);
        const int sl = (int8_t)vm_base[cl + 0x11E];
        const uint32_t sk = rd32(cl + 0x238 + 0x60 * (uint32_t)sl) + 48 * si;
        float k[12], b[12], w[12]; for (int q = 0; q < 12; q++) k[q] = rdf(sk + 4 * (uint32_t)q);
        rd34(g_cole_model, si, b); float bi[12]; inv34(b, bi); (void)bi; mul34(k, b, w);
        fprintf(stderr, "[coop ally] riglog calls %u frames %u | body (%.1f %.1f %.1f) O*S_f8 (%.1f %.1f %.1f) S_f8 (%.1f %.1f %.1f) skin*B (%.1f %.1f %.1f)\n",
                g_rig_calls, g_rig_frames, (double)D[12], (double)D[13], (double)D[14], (double)E[12], (double)E[13], (double)E[14], (double)S[12], (double)S[13], (double)S[14], (double)w[3], (double)w[7], (double)w[11]);
    }
    if (g_dop_logs == 2 && g_maptest) {
        const uint32_t m = DOP_MAPS + DOP_MAP_SZ * (g_maptest - 1), di = rd32(m + 0x60), si = rd32(m + 0x64);
        const uint32_t fd = rd32(d + 0xF8) + 64 + 64 * di, fs = rd32(cl + 0xF8) + 64 + 64 * si;
        fprintf(stderr, "[coop ally] maptest map %u dst %u src %u\n[coop ally] maptest dst f8", g_maptest - 1, di, si);
        for (uint32_t k = 0; k < 16; k++) fprintf(stderr, " %.3f", (double)rdf(fd + 4 * k));
        fprintf(stderr, "\n[coop ally] maptest src f8");
        for (uint32_t k = 0; k < 16; k++) fprintf(stderr, " %.3f", (double)rdf(fs + 4 * k));
        fprintf(stderr, "\n[coop ally] maptest dst world");
        for (uint32_t k = 0; k < 16; k++) fprintf(stderr, " %.3f", (double)rdf(rd32(d + 0xF8) + 4 * k));
        fprintf(stderr, "\n");
    }
    if (g_dop_logs == 3 && getenv("PS3RECOMP_COOP_P2_NOWRAP")) {
        /* the body's own pose is its bind pose: +0xF8 joints against its bind table, and the clone's */
        for (int w = 0; w < 2; w++) {
            const uint32_t o = w ? cl : d, md = rd32(rd32(o + 0x190) + 0x614), td = rd32(rd32(md + 0x14) + 0x24), f8 = rd32(o + 0xF8);
            const uint32_t nj = w ? g_cole_nj : g_ally_nj;
            for (uint32_t j = 0; j < nj; j++) {
                fprintf(stderr, "[coop ally] %s %2u %5X f8", w ? "cole" : "ally", j, w ? g_cole_j[j] : g_ally_j[j]);
                for (uint32_t k = 0; k < 16; k++) fprintf(stderr, " %.2f", (double)rdf(f8 + 64 + 64 * j + 4 * k));
                fprintf(stderr, " | tab");
                for (uint32_t k = 0; k < 12; k++) fprintf(stderr, " %.2f", (double)rdf(td + 48 * j + 4 * k));
                fprintf(stderr, "\n");
            }
        }
        return;
    }
}


/* ---- PS3RECOMP_COOP_P2_MODE=possess (docs/coop/POSSESS.md): phase A spike ----
 * The ally's whole proxy file spawned as the game spawns it for a mission (func_002A2B78(out, site, file id,
 * 0, -1); the file id is the character symbol, ALLIES.md 2.3), put beside the clone, and its brain logged:
 * the CNpc (vtable 0x8E0908), its CNpcSkill (class 397, func_002F6FF8(skill manager, 397)), the strategy
 * at skill +0x350. Nothing drives it yet. */
#define POSS_OUT 0x5A00B800u
#define VT_CNPC  0x8E0908u
static int g_poss = -1;
static uint32_t g_poss_c, g_poss_npc, g_poss_ms, g_poss_logs, g_poss_hero;

/* ---- phase B: the NPC follows the hidden, pad-driven clone (POSSESS.md 6) ----
 * The clone keeps P2's pad, camera, leash and menus and is hidden; the NPC is told every game frame to walk
 * to it through its own NPC skill: func_002F6C24(npc skill, 389, 10) makes a CMoveToPointSkill its child
 * (the way CNpcSkill's mode switch func_001F0FDC does), and func_002FBF60(move skill, 0, slack, goal)
 * sets the goal. Too far (a climb, a jump the NPC cannot follow): put beside the clone. */
static uint32_t g_poss_atk_ms, g_poss_atk_key, g_poss_atk_last, g_poss_mark, g_poss_cool = 900;
static uint32_t g_poss_frame, g_poss_tac, g_poss_tac_tried, g_poss_r1, g_poss_hidden, g_poss_tps;
static void set_v2(ppu_context* c, const float p[4])
{
    uint8_t* v = (uint8_t*)&c->vr[2];
    for (int i = 0; i < 4; i++) { uint32_t u; memcpy(&u, &p[i], 4); v[4*i] = u >> 24; v[4*i+1] = u >> 16; v[4*i+2] = u >> 8; v[4*i+3] = u; }
}
/* CXo::get_pos (0x46B568): the world position comes back in v2 */
static void get_pos(ppu_context* c, uint32_t o, float p[3])
{
    ppu_context sv = *c; c->gpr[3] = o; coop_call_addr(c, 0x0046B568u);
    const uint8_t* v = (const uint8_t*)&c->vr[2];
    for (int i = 0; i < 3; i++) { const uint32_t u = (uint32_t)v[4*i] << 24 | (uint32_t)v[4*i+1] << 16 | (uint32_t)v[4*i+2] << 8 | v[4*i+3]; memcpy(&p[i], &u, 4); }
    *c = sv;
}
static uint32_t g_poss_combat, g_poss_buddy, g_poss_cb_ms, g_poss_enemy_c;
static uint32_t g_poss_enemy, g_poss_enemy_tried, g_poss_spawn_ms, g_poss_killed, g_poss_hp_ms;
/* test aids: PS3RECOMP_COOP_P2_TESTENEMY=1 spawns a militia (first_thug, file 0x764, its pack is in the
 * slots in free roam) ahead of P2 once (the value in cm when > 100, else 9 m); PS3RECOMP_COOP_P2_TESTKILL_MS=n sets her hit points to 0 n ms
 * after she spawns (set_CURRENT_HIT_POINTS 0x6ABD84), once */

/* the CGun (vtable 0x8DD478) of a spawned container, or 0 */
static uint32_t container_gun(uint32_t C)
{
    const uint32_t L = ok(C, 0x30) ? rd32(C + 0x24) : 0, N = ok(C, 0x30) ? rd32(C + 0x28) : 0;
    for (uint32_t i = 0; i < N && i < 400 && ok(L, 4 * N); i++) { const uint32_t o = rd32(L + 4 * i); if (ok(o, 0x300) && rd32(o) == 0x8DD478u) return o; }
    return 0;
}
/* CNpcSkill +0x354 is its gun (set_gun 0x6B413C): with none the skill picks no mode (func_001EECF8
 * returns -1) and no tactic ever runs. The mission script gives it; here the gun of the NPC's own file. */
static void npc_arm(ppu_context* c, uint32_t npc, uint32_t C, const char* who)
{
    const uint32_t m = rd32(npc + 0x378), sk = ok(m, 0x40) ? call(c, 0x002F6FF8u, m, 397, 0) : 0, g = container_gun(C);
    if (ok(sk, 0x400) && g && !rd32(sk + 0x354)) call(c, 0x006B413Cu, sk, g, 0);
    fprintf(stderr, "[coop possess] %s armed: npc skill 0x%08X gun 0x%08X (from container 0x%08X)\n", who, sk, ok(sk, 0x400) ? rd32(sk + 0x354) : 0, C);
}
static void poss_tests(ppu_context* c, uint32_t hero, uint32_t cl, uint32_t now)
{
    if (!g_poss_enemy_tried && getenv("PS3RECOMP_COOP_P2_TESTENEMY") && now - g_poss_spawn_ms > 3000u) {
        g_poss_enemy_tried = 1;
        const uint32_t site = hero_site(hero);
        wr32(POSS_OUT + 0x40, 0);
        call6(c, 0x002A2B78u, POSS_OUT + 0x40, site, 0x764u, 0, 0xFFFFFFFFu, 0);
        const uint32_t C = rd32(POSS_OUT + 0x40), L = ok(C, 0x30) ? rd32(C + 0x24) : 0, N = ok(C, 0x30) ? rd32(C + 0x28) : 0;
        for (uint32_t i = 0; i < N && i < 200 && ok(L, 4 * N); i++) { const uint32_t o = rd32(L + 4 * i); if (ok(o, 0x2070) && rd32(o) == VT_CNPC) { g_poss_enemy = o; break; } }
        if (g_poss_enemy) {
            float fx = rdf(cl + 0xB0), fy = rdf(cl + 0xB4); const float fl = sqrtf(fx * fx + fy * fy); if (fl > 0.01f) { fx /= fl; fy /= fl; }
            const char* ed = getenv("PS3RECOMP_COOP_P2_TESTENEMY"); const float dist = ed && atoi(ed) > 100 ? (float)atoi(ed) : 900.0f;
            ppu_context sv = *c; const float p[4] = { rdf(cl + 0x90) + fx * dist, rdf(cl + 0x94) + fy * dist, rdf(cl + 0x98) + 30.0f, 1.0f };
            c->gpr[3] = g_poss_enemy; set_v2(c, p); coop_call_addr(c, 0x0046C884u); *c = sv;
            show_body(c, g_poss_enemy);   /* first_thug comes with its outfit hidden (ALLIES.md 12.3) */
            g_poss_enemy_c = C;
            /* KILLABLE_BY_NPC (CNpcSkill +0x7D9): off by default, NPC damage would not land on it */
            { const uint32_t me = rd32(g_poss_enemy + 0x378), ske = ok(me, 0x40) ? call(c, 0x002F6FF8u, me, 397, 0) : 0;
              if (ok(ske, 0x800)) { fprintf(stderr, "[coop possess] militia KILLABLE_BY_NPC was %u: set 1\n", vm_base[ske + 0x7D9]); vm_base[ske + 0x7D9] = 1; }
              else fprintf(stderr, "[coop possess] militia has no NPC skill yet (root 0x%08X)\n", ok(me, 0x40) ? rd32(me + 0x34) : 0); }
            if (getenv("PS3RECOMP_COOP_P2_TESTENEMY_ARMED")) npc_arm(c, g_poss_enemy, C, "militia");
        }
        fprintf(stderr, "[coop possess] test enemy: militia container 0x%08X, CNpc 0x%08X hp %.0f/%.0f\n", C, g_poss_enemy, ok(g_poss_enemy, 0x800) ? (double)rdf(g_poss_enemy + 0x7C0) : 0.0, ok(g_poss_enemy, 0x800) ? (double)rdf(g_poss_enemy + 0x7BC) : 0.0);
    }
    /* PS3RECOMP_COOP_P2_COMBAT=1: the game's own combat. Her strategy gets CBuddyAttackTactic (487) besides
     * the ice tactic, all tactics on (ENABLE_ALL_TACTICS' body func_0036F1CC(strategy, 1)), and each side's
     * ENEMY_OVERRIDE (CNpc +0x1FC0, setter 0x1DF148) is the other; the militia's tactics on too */
    if (getenv("PS3RECOMP_COOP_P2_COMBAT") && !g_poss_combat && ok(g_poss_enemy, 0x2070) && g_poss_npc && g_poss_tac) {
        g_poss_combat = 1;
        const uint32_t mk = rd32(g_poss_npc + 0x378), sk = call(c, 0x002F6FF8u, mk, 397, 0), st = ok(sk, 0x360) ? rd32(sk + 0x350) : 0;
        g_poss_buddy = ok(st, 0x40) ? call(c, 0x00381B88u, st, 487, 0) : 0;
        if (ok(st, 0x40)) call(c, 0x0036F1CCu, st, 1, 0);
        call(c, 0x001DF148u, g_poss_npc, g_poss_enemy, 0);
        /* the spawned militia comes with no root skill (no brain): its init script first, then the NPC skill as
         * root with Kuo's root argument (func_002F6C38 applies a pending root request, as coop.c does) */
        const uint32_t me = rd32(g_poss_enemy + 0x378);
        if (ok(me, 0x40) && !rd32(me + 0x34)) { call(c, 0x001B0BCCu, g_poss_enemy, 0, 0); fprintf(stderr, "[coop possess] militia init script: root 0x%08X\n", rd32(me + 0x34)); }
        if (ok(me, 0x40) && !rd32(me + 0x34)) {
            const uint32_t kr = rd32(mk + 0x34), arg = ok(kr, 0x24) ? rd32(kr + 0x20) : 0;
            wr32(me + 0x28, 397); wr32(me + 0x2C, arg);
            call(c, 0x002F6C38u, me, 397, arg);
            fprintf(stderr, "[coop possess] militia root set (397, arg 0x%X): 0x%08X vt 0x%08X\n", arg, rd32(me + 0x34), ok(rd32(me + 0x34), 4) ? rd32(rd32(me + 0x34)) : 0);
        }
        const uint32_t ske = ok(me, 0x40) ? call(c, 0x002F6FF8u, me, 397, 0) : 0, ste = ok(ske, 0x360) ? rd32(ske + 0x350) : 0;
        if (ok(ske, 0x800)) { fprintf(stderr, "[coop possess] militia KILLABLE_BY_NPC was %u: set 1\n", vm_base[ske + 0x7D9]); vm_base[ske + 0x7D9] = 1; }
        if (ok(ste, 0x40)) call(c, 0x0036F1CCu, ste, 1, 0);
        call(c, 0x001DF148u, g_poss_enemy, g_poss_npc, 0);
        npc_arm(c, g_poss_enemy, g_poss_enemy_c, "militia");
        /* an order: without one the NPC skill has no brain object (+0x354) and picks no mode (func_001EECF8
         * returns -1). SET_ASSAULT_ORDER (0x4E4C9C, args [0] target, mask 1: the rest default) each at the other */
        { const uint32_t kk = rd32(g_poss_npc + 0x1280), km = rd32(g_poss_enemy + 0x1280);
          fprintf(stderr, "[coop possess] kinds: Kuo %d (+1294 %d, %d hostile entries) militia %d (+1294 %d, %d) | relation Kuo->militia %d, militia->Kuo %d\n",
                  (int)kk, (int)rd32(g_poss_npc + 0x1294), (int)rd32(g_poss_npc + 0x1290 + 4), (int)km, (int)rd32(g_poss_enemy + 0x1294), (int)rd32(g_poss_enemy + 0x1290 + 4),
                  (int)call(c, 0x003441A8u, g_poss_npc, g_poss_enemy, 0), (int)call(c, 0x003441A8u, g_poss_enemy, g_poss_npc, 0));
          const char* hs = getenv("PS3RECOMP_COOP_P2_HOSTILE");
          if (hs) {   /* SET_HOSTILE_FACTION's body func_00346DBC(step, faction kind, relation) both ways */
              call(c, 0x00346DBCu, g_poss_npc, km, (uint32_t)atoi(hs)); call(c, 0x00346DBCu, g_poss_enemy, kk, (uint32_t)atoi(hs));
              fprintf(stderr, "[coop possess] hostile factions set (%d): relation Kuo->militia %d, militia->Kuo %d, Kuo +1DE8 %08X militia +1DE8 %08X\n", atoi(hs),
                      (int)call(c, 0x003441A8u, g_poss_npc, g_poss_enemy, 0), (int)call(c, 0x003441A8u, g_poss_enemy, g_poss_npc, 0), rd32(g_poss_npc + 0x1DE8), rd32(g_poss_enemy + 0x1DE8));
          } }
        if (getenv("PS3RECOMP_COOP_P2_COMBAT")[0] == '2') {
            memset(vm_base + 0x5A00BA00u, 0, 0x40); wr32(0x5A00BA00u, g_poss_enemy); call(c, 0x004E4C9Cu, sk, 0x5A00BA00u, 1);
            memset(vm_base + 0x5A00BA00u, 0, 0x40); wr32(0x5A00BA00u, g_poss_npc); if (ok(ske, 0x400)) call(c, 0x004E4C9Cu, ske, 0x5A00BA00u, 1);
            fprintf(stderr, "[coop possess] assault orders given\n");
        }
        { const uint32_t r0 = ok(me, 0x40) ? rd32(me + 0x34) : 0; fprintf(stderr, "[coop possess] militia skill mgr 0x%08X root 0x%08X vt 0x%08X\n", me, r0, ok(r0, 4) ? rd32(r0) : 0); }
        fprintf(stderr, "[coop possess] combat test: Kuo strategy 0x%08X + buddy tactic 0x%08X vt 0x%08X; militia skill 0x%08X strategy 0x%08X vt 0x%08X; enemy overrides set\n",
                st, g_poss_buddy, ok(g_poss_buddy, 4) ? rd32(g_poss_buddy) : 0, ske, ste, ok(ste, 4) ? rd32(ste) : 0);
    }
    if (g_poss_combat && now - g_poss_cb_ms > 1000u) {
        g_poss_cb_ms = now;
        { const uint32_t a = call(c, 0x002F6FF8u, rd32(g_poss_npc + 0x378), 397, 0), b = ok(g_poss_enemy, 0x400) ? call(c, 0x002F6FF8u, rd32(g_poss_enemy + 0x378), 397, 0) : 0;
          fprintf(stderr, "[coop possess] tracking: Kuo +1DE8 %08X enemy %08X | militia +1DE8 %08X enemy %08X\n", rd32(g_poss_npc + 0x1DE8), ok(rd32(g_poss_npc + 0x1DE8), 0x20) ? rd32(rd32(g_poss_npc + 0x1DE8) + 0x14) : 0,
                  ok(g_poss_enemy, 0x2000) ? rd32(g_poss_enemy + 0x1DE8) : 0, ok(g_poss_enemy, 0x2000) && ok(rd32(g_poss_enemy + 0x1DE8), 0x20) ? rd32(rd32(g_poss_enemy + 0x1DE8) + 0x14) : 0);
          fprintf(stderr, "[coop possess] brains: Kuo +354 %08X +360 %d +3A4 %d +350 %08X | militia +354 %08X +360 %d +3A4 %d +350 %08X\n",
                  ok(a, 0x400) ? rd32(a + 0x354) : 0, ok(a, 0x400) ? (int)rd32(a + 0x360) : -9, ok(a, 0x400) ? (int)rd32(a + 0x3A4) : -9, ok(a, 0x400) ? rd32(a + 0x350) : 0,
                  ok(b, 0x400) ? rd32(b + 0x354) : 0, ok(b, 0x400) ? (int)rd32(b + 0x360) : -9, ok(b, 0x400) ? (int)rd32(b + 0x3A4) : -9, ok(b, 0x400) ? rd32(b + 0x350) : 0); }
        fprintf(stderr, "[coop possess] combat: Kuo hp %.0f, militia hp %.0f | ice active %d +654 %d +5E8 %08X | buddy active %d | Kuo child vt %08X\n",
                (double)rdf(g_poss_npc + 0x7C0), ok(g_poss_enemy, 0x800) ? (double)rdf(g_poss_enemy + 0x7C0) : -1.0,
                (int)(call(c, 0x0036E42Cu, g_poss_tac, 0, 0) & 0xFF), (int)rd32(g_poss_tac + 0x654), rd32(g_poss_tac + 0x5E8),
                ok(g_poss_buddy, 0x10) ? (int)(call(c, 0x0036E42Cu, g_poss_buddy, 0, 0) & 0xFF) : -1,
                ok(rd32(call(c, 0x002F6FF8u, rd32(g_poss_npc + 0x378), 397, 0) + 0x24), 4) ? rd32(rd32(call(c, 0x002F6FF8u, rd32(g_poss_npc + 0x378), 397, 0) + 0x24)) : 0);
    }
    const char* tk = getenv("PS3RECOMP_COOP_P2_TESTKILL_MS");
    if (tk && !g_poss_killed && g_poss_npc && now - g_poss_spawn_ms > (uint32_t)atoi(tk)) {
        g_poss_killed = 1;
        ppu_context sv = *c; c->gpr[3] = g_poss_npc; c->fpr[1] = 0.0; coop_call_addr(c, 0x006ABD84u); *c = sv;
        fprintf(stderr, "[coop possess] test kill: %s hit points set to 0 (now %.0f)\n", g_def->pack, (double)rdf(g_poss_npc + 0x7C0));
    }
    /* health readout (the log for now; no overlay API in the port to draw on): every 2 s, and the enemy's */
    if (now - g_poss_hp_ms > 2000u && g_poss_npc) {
        g_poss_hp_ms = now;
        fprintf(stderr, "[coop possess] hp %s %.0f/%.0f%s", g_def->pack, (double)rdf(g_poss_npc + 0x7C0), (double)rdf(g_poss_npc + 0x7BC), "");
        if (ok(g_poss_enemy, 0x800) && rd32(g_poss_enemy) == VT_CNPC) fprintf(stderr, " | enemy %.0f/%.0f", (double)rdf(g_poss_enemy + 0x7C0), (double)rdf(g_poss_enemy + 0x7BC));
        fprintf(stderr, "\n");
    }
}
static void poss_drive(ppu_context* c, uint32_t hero, uint32_t cl, uint32_t now)
{
    (void)hero;
    const uint32_t fr = rd32(0x9BFC74u);
    if (fr == g_poss_frame) return;
    g_poss_frame = fr;
    const uint32_t npc = g_poss_npc;
    if (!ok(npc, 0x2070) || rd32(npc) != VT_CNPC) { fprintf(stderr, "[coop possess] the NPC went away: spawn again\n"); g_poss_npc = 0; g_poss_c = 0; g_poss_ms = now; return; }
    if (!g_poss_hidden) { g_poss_hidden = 1; g_poss_spawn_ms = now; hide_body(c, cl); hide_kit(c, cl); }
    poss_tests(c, hero, cl, now);
    /* death: respawn beside P1 (a new spawn of the file; the old body is unspawned) */
    if ((call(c, 0x001DC2F4u, npc, 0, 0) & 0xFF) == 1) {
        fprintf(stderr, "[coop possess] %s is dead: unspawn and spawn again\n", g_def->pack);
        call(c, 0x001B1AC8u, npc, 0, 0);
        g_poss_npc = 0; g_poss_c = 0; g_poss_ms = now; g_poss_tac = 0; g_poss_tac_tried = 0; g_poss_mark = 0;
        return;
    }
    const uint32_t mgr = rd32(npc + 0x378), sk = ok(mgr, 0x40) ? call(c, 0x002F6FF8u, mgr, 397, 0) : 0;
    if (!ok(sk, 0x820)) return;
    const float dx = rdf(cl + 0x90) - rdf(npc + 0x90), dy = rdf(cl + 0x94) - rdf(npc + 0x94), dz = rdf(cl + 0x98) - rdf(npc + 0x98);
    if (dx * dx + dy * dy > 1200.0f * 1200.0f || dz * dz > 600.0f * 600.0f) {
        ppu_context sv = *c; const float p[4] = { rdf(cl + 0x90), rdf(cl + 0x94), rdf(cl + 0x98) + 30.0f, 1.0f };
        c->gpr[3] = npc; set_v2(c, p); coop_call_addr(c, 0x0046C884u); *c = sv;
        if (g_poss_tps++ < 20) fprintf(stderr, "[coop possess] %s too far from P2 (%.0f cm): put back\n", g_def->pack, (double)sqrtf(dx * dx + dy * dy + dz * dz));
        return;
    }
    if (g_poss_combat && getenv("PS3RECOMP_COOP_P2_COMBAT_NOMOVE")) return;   /* combat test: her tactics own the skills */
    /* the CMoveToPointSkill (389) in the NPC's chain, found by class; pushed when it is not there yet (the
     * push takes effect on the manager's next tick, so it is asked again only after 500 ms) */
    static uint32_t push_ms; static int pushes;
    uint32_t mv = call(c, 0x002F6FF8u, mgr, 389, 0);
    if (!ok(mv, 0x180) || rd32(mv) != 0x8E4CA8u) {
        if (now - push_ms > 500u) { push_ms = now; call(c, 0x002F6C24u, sk, 389, 10); if (pushes++ < 6) fprintf(stderr, "[coop possess] move skill pushed (child 0x%08X vt 0x%08X)\n", rd32(sk + 0x24), ok(rd32(sk + 0x24), 4) ? rd32(rd32(sk + 0x24)) : 0); }
        return;
    }
    { static int said; if (!said++) { fprintf(stderr, "[coop possess] move skill 0x%08X (CMoveToPointSkill) live; goals from P2's hidden clone; words:", mv);
        for (uint32_t k = 0; k < 0x180; k += 4) fprintf(stderr, " %X=%08X", k, rd32(mv + k)); fprintf(stderr, "\n"); } }
    /* speed: the move skill's MASTER_MOVE_SPEED (member off 0x30 of the movement block at +0x40: +0x70,
     * measured 1.0; MAX_MOVE_SPEED +0x68 is FLT_MAX, the clip sets the pace) grows with the distance to the
     * leader, 1.0 within 3 m up to 2.4 at 9 m */
    { const float d = sqrtf(dx * dx + dy * dy), m = fminf(2.4f, fmaxf(1.0f, 1.0f + (d - 300.0f) / 430.0f));
      if (rdf(mv + 0x70) > 0.05f && rdf(mv + 0x70) < 5.0f) wrf(mv + 0x70, m); }
    { ppu_context sv = *c; const float p[4] = { rdf(cl + 0x90), rdf(cl + 0x94), rdf(cl + 0x98), 1.0f };
      c->gpr[3] = mv; c->gpr[4] = 0; c->fpr[1] = 80.0; set_v2(c, p); coop_call_addr(c, 0x002FBF60u); *c = sv; }
    /* her ice attack tactic: added once to the custom strategy (func_00381B88(strategy, 486), ADD_TACTIC's
     * body); its attack table (+0x50 vector of 176 B entries, +0x54 count, id in word 0) is filled by the
     * mission script's SET_ATTACK_PARAMS */
    if (!g_poss_tac_tried && g_def->sym == 0x78Eu) {
        g_poss_tac_tried = 1;
        const uint32_t st = rd32(sk + 0x350);
        g_poss_tac = ok(st, 0x40) ? call(c, 0x00381B88u, st, 486, 0) : 0;
        fprintf(stderr, "[coop possess] CAngelIceAttackTactic: 0x%08X vt 0x%08X, attacks %d\n", g_poss_tac, ok(g_poss_tac, 4) ? rd32(g_poss_tac) : 0, ok(g_poss_tac, 0x60) ? (int)rd32(g_poss_tac + 0x54) : -1);
    }
    const uint32_t pw = rd32(0xA05F60u + 0x1C);
    /* R1: Kuo's ice attack. The attack table entry (176 B: +0 id, +4 attack animation key played through
     * the NPC skill func_001F5C5C(skill, key, 49, 0, -1), +8 aim key made as a CAnimBlendAim (type 839) from
     * her dictionary, +0xC 506 by default) is created by SET_ATTACK_PARAMS (0x4E58A4, mask 7 = id, attack
     * animation, aim) when the id is new. Her own aim blend is 0x39289; which of the CAnimation keys around
     * it is the throw: 0x39288 (measured: the ice stream; 0x3928D is her idle, 0x3928E her move set).
     * PS3RECOMP_COOP_P2_ATK=key forces another, PS3RECOMP_COOP_P2_ATKSCAN=1 tries the list in turn. The target
     * is still P1 (an object is needed); the aim marker is the next step. */
    static const uint32_t cand[] = { 0x39288, 0x3928A, 0x3928B, 0x3928D, 0x3928F, 0x39290, 0x39291, 0x39292, 0x39293, 0x39294, 0x392B2, 0x392B3, 0x392DD, 0x392DF, 0x392E0, 0x392E1 };
    static unsigned ci;
    /* the target: the object under P2's reticle (the hidden clone's gun skill: root of its chain,
     * RETICLE_TARGET_OBJECT +0xD08), when it is an NPC that is neither P1 nor her; else her own CGunTarget
     * (vtable 0x8DD718, a CXo of her file) put 15 m ahead of P2's facing at chest height */
    uint32_t tgt = 0;
    { const uint32_t cm = rd32(cl + 0x378), gun = ok(cm, 0x40) ? rd32(cm + 0x34) : 0, ro = ok(gun, 0xD10) ? rd32(gun + 0xD08) : 0;
      if (ok(ro, 0x100) && ro != hero && ro != npc && ro != cl && rd32(ro) == VT_CNPC) tgt = ro; }
    if (!tgt && ok(g_poss_enemy, 0x800) && rd32(g_poss_enemy) == VT_CNPC && rdf(g_poss_enemy + 0x7C0) > 0.0f) tgt = g_poss_enemy;   /* the test enemy */
    if (!tgt && ok(g_poss_mark, 0x100)) {
        float fx = rdf(cl + 0xB0), fy = rdf(cl + 0xB4); const float fl = sqrtf(fx * fx + fy * fy);
        if (fl > 0.01f) { fx /= fl; fy /= fl; }
        ppu_context sv = *c; const float p[4] = { rdf(cl + 0x90) + fx * 700.0f, rdf(cl + 0x94) + fy * 700.0f, rdf(cl + 0x98) + 120.0f, 1.0f };
        c->gpr[3] = g_poss_mark; set_v2(c, p); coop_call_addr(c, 0x0046C884u); *c = sv;
        tgt = g_poss_mark;
    }
    /* R1 pressed or held: fire, then hold the cooldown; a forced attack still on (+0x654 != -1) is ended first
     * (END_FORCED_ATTACK's body, func_0006C810), else the tactic keeps the first one forever */
    if ((pw & 0x400u) && now - g_poss_atk_last >= g_poss_cool && ok(g_poss_tac, 0x700) && tgt) {
        const char* fa = getenv("PS3RECOMP_COOP_P2_ATK");
        const uint32_t key = fa ? (uint32_t)strtoul(fa, NULL, 0) : (getenv("PS3RECOMP_COOP_P2_ATKSCAN") ? cand[ci++ % (sizeof cand / sizeof cand[0])] : 0x39288u);
        if ((int32_t)rd32(g_poss_tac + 0x654) != -1 || rd32(g_poss_tac + 0x658) != 0xFFFFFFFFu) call(c, 0x0006C810u, g_poss_tac, 0, 0);
        memset(vm_base + 0x5A00B900u, 0, 0xA0);
        wr32(0x5A00B900u, key); wr32(0x5A00B904u, key); wr32(0x5A00B908u, 0x39289u);
        call(c, 0x004E58A4u, g_poss_tac, 0x5A00B900u, 7);
        call6(c, 0x0006C87Cu, g_poss_tac, key, tgt, 0, 0, 0);
        g_poss_atk_ms = now; g_poss_atk_key = key; g_poss_atk_last = now;
        { float tp[3], kp[3]; get_pos(c, tgt, tp); get_pos(c, npc, kp);
          fprintf(stderr, "[coop possess] R1: attack 0x%X at %s 0x%08X (%.0f,%.0f,%.0f), Kuo at (%.0f,%.0f,%.0f), %.0f cm: +654 %d +658 %X\n", key,
                  tgt == g_poss_mark ? "the aim marker" : tgt == g_poss_enemy ? "the test enemy" : "the NPC under the reticle", tgt,
                  (double)tp[0], (double)tp[1], (double)tp[2], (double)kp[0], (double)kp[1], (double)kp[2],
                  (double)sqrtf((tp[0]-kp[0])*(tp[0]-kp[0])+(tp[1]-kp[1])*(tp[1]-kp[1])+(tp[2]-kp[2])*(tp[2]-kp[2])), (int)rd32(g_poss_tac + 0x654), rd32(g_poss_tac + 0x658)); }
    }
    if (g_poss_atk_ms && now - g_poss_atk_ms > 700u) {
        fprintf(stderr, "[coop possess] attack 0x%X after 700 ms: +654 %d +5EC %08X active %d npc child vt %08X\n", g_poss_atk_key, (int)rd32(g_poss_tac + 0x654), rd32(g_poss_tac + 0x5EC),
                (int)(call(c, 0x0036E42Cu, g_poss_tac, 0, 0) & 0xFF), ok(rd32(sk + 0x24), 4) ? rd32(rd32(sk + 0x24)) : 0);
        g_poss_atk_ms = 0;
    }
    g_poss_r1 = pw;
}

static void poss_tick(ppu_context* c, uint32_t hero, uint32_t cl)
{
    if (g_poss < 0) { const char* m = getenv("PS3RECOMP_COOP_P2_MODE"); g_poss = m && !strcasecmp(m, "possess"); }
    if (!g_poss || g_state != A_READY || !cl) return;
    if (g_poss_hero != hero) { g_poss_hero = hero; g_poss_c = g_poss_npc = 0; g_poss_logs = 0; g_poss_ms = 0; g_poss_hidden = 0; g_poss_tac = 0; g_poss_tac_tried = 0; g_poss_enemy = 0; g_poss_enemy_tried = 0; g_poss_killed = 0; g_poss_combat = 0; g_poss_buddy = 0; }
    const uint32_t now = ms_now();
    if (!g_poss_c) {
        if (!g_poss_ms) { g_poss_ms = now; return; }
        if (now - g_poss_ms < 2000u) return;
        g_poss_c = 1;   /* one try a world */
        const uint32_t site = hero_site(hero);
        if (!site) { fprintf(stderr, "[coop possess] no hero site\n"); return; }
        wr32(POSS_OUT, 0);
        call6(c, 0x002A2B78u, POSS_OUT, site, g_def->sym, 0, 0xFFFFFFFFu, 0);
        const uint32_t C = rd32(POSS_OUT);
        if (!ok(C, 0x30)) { fprintf(stderr, "[coop possess] spawn of file 0x%X gave no container\n", g_def->sym); return; }
        g_poss_c = C; g_poss_mark = 0;
        { const char* cd = getenv("PS3RECOMP_COOP_P2_COOLDOWN_MS"); if (cd && atoi(cd) > 0) g_poss_cool = (uint32_t)atoi(cd); }
        const uint32_t L = rd32(C + 0x24), N = rd32(C + 0x28);
        fprintf(stderr, "[coop possess] %s: container 0x%08X, %u objects:", g_def->pack, C, N);
        for (uint32_t i = 0; i < N && i < 200 && ok(L, 4 * N); i++) {
            const uint32_t o = rd32(L + 4 * i);
            if (!ok(o, 0x20)) continue;
            fprintf(stderr, " %u:%08X", i, rd32(o));
            if (rd32(o) == VT_CNPC && !g_poss_npc) g_poss_npc = o;
            if (rd32(o) == 0x8DD718u && !g_poss_mark) g_poss_mark = o;   /* her CGunTarget: the aim marker */
        }
        fprintf(stderr, "\n");
        if (!g_poss_npc) { fprintf(stderr, "[coop possess] no CNpc in the container\n"); return; }
        npc_arm(c, g_poss_npc, C, g_def->pack);   /* her own gun: the NPC skill needs one to fight (POSSESS.md 10) */
        /* beside the clone */
        { ppu_context sv = *c; float p[4] = { rdf(cl + 0x90) + 200.0f, rdf(cl + 0x94), rdf(cl + 0x98) + 50.0f, 1.0f };
          c->gpr[3] = g_poss_npc; uint8_t* v = (uint8_t*)&c->vr[2];
          for (int i = 0; i < 4; i++) { uint32_t u; memcpy(&u, &p[i], 4); v[4*i] = u >> 24; v[4*i+1] = u >> 16; v[4*i+2] = u >> 8; v[4*i+3] = u; }
          coop_call_addr(c, 0x0046C884u); *c = sv; }
        const uint32_t mgr = rd32(g_poss_npc + 0x378), sk = ok(mgr, 0x40) ? call(c, 0x002F6FF8u, mgr, 397, 0) : 0;
        const uint32_t st = ok(sk, 0x360) ? rd32(sk + 0x350) : 0;
        fprintf(stderr, "[coop possess] CNpc 0x%08X record 0x%08X skill mgr 0x%08X npc skill 0x%08X strategy 0x%08X vt 0x%08X | strategy words:",
                g_poss_npc, rd32(g_poss_npc + 0x14), mgr, sk, st, ok(st, 4) ? rd32(st) : 0);
        for (uint32_t k = 0; k < 0x60 && ok(st, 0x60); k += 4) fprintf(stderr, " %08X", rd32(st + k));
        fprintf(stderr, "\n");
        g_poss_ms = now;
        return;
    }
    if (g_poss_npc) poss_drive(c, hero, cl, now);
    if (g_poss_npc && g_poss_logs < 20 && now - g_poss_ms > 1000u) {
        g_poss_ms = now; g_poss_logs++;
        const uint32_t mgr = rd32(g_poss_npc + 0x378);
        fprintf(stderr, "[coop possess] npc vt 0x%08X at (%.0f,%.0f,%.0f), clone (%.0f,%.0f,%.0f), hero (%.0f,%.0f) | skills root 0x%08X vt 0x%08X\n", rd32(g_poss_npc),
                (double)rdf(g_poss_npc + 0x90), (double)rdf(g_poss_npc + 0x94), (double)rdf(g_poss_npc + 0x98),
                (double)rdf(cl + 0x90), (double)rdf(cl + 0x94), (double)rdf(cl + 0x98), (double)rdf(hero + 0x90), (double)rdf(hero + 0x94),
                ok(mgr, 0x40) ? rd32(mgr + 0x34) : 0, ok(mgr, 0x40) && ok(rd32(mgr + 0x34), 4) ? rd32(rd32(mgr + 0x34)) : 0);
    }
}

/* ---- PS3RECOMP_COOP_P2_SCANKUO=1 (POSSESS.md 11): find the live, script-configured Kuo of a mission and
 * dump what the mission set on her. Her record = entry 0 of her proxy file (0x78D kuo_fbi, 0x78E conduit,
 * 0x78F prisoner); a CNpc (0x8E0908) whose +0x14 is that record is her. Guest heap scanned for it. */
static const char* vt_name(uint32_t vt)
{
    switch (vt) {
    case 0x8E0908u: return "CNpc"; case 0x8E0C70u: return "CNpcSkill"; case 0x8D4F98u: return "CAngelCustomStrategy";
    case 0x931CA8u: return "CSkirmishStrategy"; case 0x8D7A58u: return "CAngelIceAttackTactic"; case 0x8D79D0u: return "CBuddyAttackTactic";
    case 0x8D7B28u: return "CFollowHeroTactic"; case 0x8DD478u: return "CGun"; case 0x8E4CA8u: return "CMoveToPointSkill";
    case 0x8E52A0u: return "CAnimSkill"; case 0x8E7F98u: return "CCustomStrategy"; case 0x8D9D60u: return "CDevilStrategy";
    default: return "";
    }
}
static void dump_ptrs(const char* tag, uint32_t o, uint32_t n)
{
    fprintf(stderr, "[coop kuoscan] %s 0x%08X vt %08X:", tag, o, ok(o, 4) ? rd32(o) : 0);
    for (uint32_t k = 4; k < n && ok(o, k + 4); k += 4) {
        const uint32_t w = rd32(o + k);
        if (w >= 0x40000000u && w < 0x50000000u && ok(w, 8)) { const uint32_t vt = rd32(w); if (vt >= 0x8D0000u && vt < 0x940000u) fprintf(stderr, " +%X=%08X(%08X %s)", k, w, vt, vt_name(vt)); }
    }
    fprintf(stderr, "\n");
}
static uint32_t g_ks_ms, g_ks_n;
static void kuo_scan(ppu_context* c)
{
    static int on = -1; if (on < 0) on = getenv("PS3RECOMP_COOP_P2_SCANKUO") != NULL;
    if (!on) return;
    const uint32_t now = ms_now();
    if (now - g_ks_ms < 4000u || g_ks_n > 40) return;
    g_ks_ms = now; g_ks_n++;
    uint32_t recs[3] = { 0 }; static const uint32_t syms[3] = { 0x78Du, 0x78Eu, 0x78Fu };
    for (int i = 0; i < 3; i++) {
        const uint32_t h = call(c, 0x000AAFB4u, PROXY_REG, 0, syms[i]);
        if (ok(h, 0x18) && rd32(h) == syms[i] && rd32(h + 0x14)) { const uint32_t cell = rd32(rd32(h + 0x10)); recs[i] = ok(cell, 4) ? rd32(cell) : 0; }
    }
    if (!recs[0] && !recs[1] && !recs[2]) { fprintf(stderr, "[coop kuoscan] no Kuo pack loaded\n"); return; }
    int found = 0;
    for (uint32_t a = 0x40000000u; a < 0x4C000000u && found < 4; a += 0x10) {
        if (rd32(a) != VT_CNPC) continue;
        const uint32_t r = rd32(a + 0x14);
        int i = -1; for (int k = 0; k < 3; k++) if (recs[k] && r == recs[k]) i = k;
        if (i < 0) continue;
        found++;
        const uint32_t mgr = rd32(a + 0x378), sk = ok(mgr, 0x40) ? call(c, 0x002F6FF8u, mgr, 397, 0) : 0;
        const uint32_t gun = ok(sk, 0x400) ? rd32(sk + 0x354) : 0, st = ok(sk, 0x400) ? rd32(sk + 0x350) : 0;
        float p[3]; get_pos(c, a, p);
        fprintf(stderr, "[coop kuoscan] Kuo (file 0x%X) CNpc 0x%08X at (%.0f,%.0f,%.0f) hp %.0f/%.0f kind %d | skill 0x%08X mode +360 %d +3A4 %d +3A0 %u | gun 0x%08X vt %08X clip %d/%d | strategy 0x%08X vt %08X %s | root 0x%08X vt %08X child %08X | killable %u\n",
                syms[i], a, (double)p[0], (double)p[1], (double)p[2], (double)rdf(a + 0x7C0), (double)rdf(a + 0x7BC), (int)rd32(a + 0x1280),
                sk, ok(sk, 0x400) ? (int)rd32(sk + 0x360) : -9, ok(sk, 0x400) ? (int)rd32(sk + 0x3A4) : -9, ok(sk, 0x400) ? vm_base[sk + 0x3A0] : 0,
                gun, ok(gun, 4) ? rd32(gun) : 0, ok(gun, 0x300) ? (int)rd32(gun + 0x2D4) : -1, ok(gun, 0x300) ? (int)rd32(gun + 0x2D8) : -1,
                st, ok(st, 4) ? rd32(st) : 0, ok(st, 4) ? vt_name(rd32(st)) : "", rd32(mgr + 0x34), ok(rd32(mgr + 0x34), 4) ? rd32(rd32(mgr + 0x34)) : 0,
                ok(sk, 0x30) && ok(rd32(sk + 0x24), 4) ? rd32(rd32(sk + 0x24)) : 0, ok(sk, 0x800) ? vm_base[sk + 0x7D9] : 0);
        if (g_ks_n <= 3 || (g_ks_n % 5) == 0) {
            if (ok(st, 0x200)) dump_ptrs("strategy", st, 0x200);
            if (ok(sk, 0x820)) dump_ptrs("npc skill", sk, 0x820);
            if (ok(gun, 0x300)) { dump_ptrs("gun", gun, 0x300); fprintf(stderr, "[coop kuoscan] gun record 0x%08X type 0x%X\n", rd32(gun + 0x14), ok(rd32(gun + 0x14), 4) ? rd32(rd32(gun + 0x14)) : 0); }
            /* tactics reachable from the strategy: one level */
            for (uint32_t k = 4; k < 0x200 && ok(st, 0x200); k += 4) {
                const uint32_t w = rd32(st + k);
                if (!(w >= 0x40000000u && w < 0x50000000u && ok(w, 0x700))) continue;
                const uint32_t vt = rd32(w);
                if (vt == 0x8D7A58u || vt == 0x8D79D0u) {
                    const int n = (int)rd32(w + 0x54); const uint32_t tab = rd32(w + 0x50);
                    fprintf(stderr, "[coop kuoscan] %s 0x%08X: attacks %d, current +5EC %08X forced +654 %d +658 %X target +5E8 %08X prio %d", vt_name(vt), w, n, rd32(w + 0x5EC), (int)rd32(w + 0x654), rd32(w + 0x658), rd32(w + 0x5E8), (int)rd32(w + 0x28));
                    for (int e = 0; e < n && e < 8 && ok(tab, 176 * (uint32_t)n); e++) {
                        fprintf(stderr, " | entry %d:", e);
                        for (uint32_t q = 0; q < 0x40; q += 4) fprintf(stderr, " %08X", rd32(tab + 176 * (uint32_t)e + q));
                    }
                    fprintf(stderr, "\n");
                }
            }
        }
    }
    if (!found) fprintf(stderr, "[coop kuoscan] Kuo records 0x%08X/0x%08X/0x%08X loaded, no CNpc of them in 0x40000000..0x4C000000\n", recs[0], recs[1], recs[2]);
}

void coop_ally_tick(struct ppu_context* c, uint32_t hero, uint32_t cl)
{
    kuo_scan(c);
    poss_tick(c, hero, cl);
    if (g_poss > 0) return;   /* possess: no doppelganger body (the clone stays Cole for now) */
    if (g_state != A_READY || g_body_full != BODY_DOP) return;
    if (g_dop && hero != g_dop_hero) { g_dop = 0; g_dop_cl = 0; g_dop_tried = 0; }   /* a new world took the old objects */
    if (g_dop && (cl != g_dop_cl || !ok(g_dop, 0x1CF0) || rd32(g_dop) != VT_DOP)) dop_drop(c, cl ? "the clone changed" : "the clone goes");
    if (!cl || !ok(cl, 0x400)) { g_cl_seen = 0; return; }
    if (cl != g_cl_seen) { g_cl_seen = cl; g_cl_seen_ms = ms_now(); g_dop_tried = 0; }
    if (!g_dop) {
        if (g_dop_tried || ms_now() - g_cl_seen_ms < 1500u) return;   /* after the clone has been placed and run a few frames */
        g_dop_tried = 1;
        g_dop = dop_attach(c, cl);
        if (g_dop) { g_dop_cl = cl; g_dop_hero = hero; g_dop_t0 = g_dop_log_ms = ms_now(); g_dop_logs = 0; nat_attach(c, g_dop); }
        return;
    }
    if (!g_rigid_off) dop_rigid_tick(cl);
    nat_tick(c, cl);
    if (g_dop_logs < (getenv("PS3RECOMP_COOP_P2_RIGLOG") ? 40 : 4) && ms_now() - g_dop_log_ms > (getenv("PS3RECOMP_COOP_P2_RIGLOG") ? 500u : 2000u)) { g_dop_log_ms = ms_now(); g_dop_logs++; dop_log(cl); }
}

/* Once a frame after the world update (coop.c's render-driver hook): the head and face joints of the ally
 * body take the final skin matrix (pose buffer, 48 B a joint) of the Cole joint they ride, so the head moves
 * rigidly with Cole's neck, in the frame being drawn. The pose buffer the renderer reads is the one of the
 * current slot (obj+0x11E: +0x238 + slot*0x60), written by each object's job during the update. */
void coop_ally_frame(void)
{
    const float xw = g_anim_native > 0 ? g_xw : 1.0f;
    if (xw <= 0.0f) return;   /* the ally's own clips drive the body */
    if (!g_dop || !g_nhead || !g_dop_cl || !ok(g_dop, 0x1CF0) || rd32(g_dop) != VT_DOP || !ok(g_dop_cl, 0x400)) return;
    const int sd = (int8_t)vm_base[g_dop + 0x11E], sc = (int8_t)vm_base[g_dop_cl + 0x11E];
    if (sd < 0 || sd > 1 || sc < 0 || sc > 1) return;
    const uint32_t bd = rd32(g_dop + 0x238 + 0x60 * (uint32_t)sd), bc = rd32(g_dop_cl + 0x238 + 0x60 * (uint32_t)sc);
    if (!ok(bd, 48 * (g_ally_nodes ? g_ally_nodes : g_ally_nj)) || !ok(bc, 48 * (g_cole_nodes ? g_cole_nodes : g_cole_nj))) return;
    /* Cole's rig carries scale in its binds (38: 0.5 on one axis, the arm joints 1.2..1.5), so his skin
     * matrices are not rigid. Every copied matrix is made rigid about the Cole joint's bind position: the
     * rotation orthonormalized (Gram-Schmidt on the columns) at the object's uniform scale (the root's, 1.11),
     * the joint itself kept where Cole's skin puts it */
    float s0 = 1.0f;
    { const float a = rdf(bc), b = rdf(bc + 16), cc = rdf(bc + 32); s0 = sqrtf(a * a + b * b + cc * cc); if (!(s0 > 0.1f && s0 < 10.0f)) s0 = 1.0f; }
    for (uint32_t i = 0; i < g_nhead; i++) {
        const uint32_t src = (g_head[i].own ? bd : bc) + 48 * g_head[i].cj, dst = bd + 48 * g_head[i].aj;
        if (g_head[i].own || !g_chain) { memcpy(vm_base + dst, vm_base + src, 48); continue; }
        float k[12], r[12], o[12];
        for (int q = 0; q < 12; q++) k[q] = rdf(src + 4 * (uint32_t)q);
        const float* pb = g_head[i].pb;
        float c0[3] = { k[0], k[4], k[8] }, c1[3] = { k[1], k[5], k[9] }, c2[3];
        float n0 = sqrtf(c0[0] * c0[0] + c0[1] * c0[1] + c0[2] * c0[2]);
        if (n0 < 1e-6f) { memcpy(vm_base + dst, vm_base + src, 48); continue; }
        for (int q = 0; q < 3; q++) c0[q] /= n0;
        const float dp = c0[0] * c1[0] + c0[1] * c1[1] + c0[2] * c1[2];
        for (int q = 0; q < 3; q++) c1[q] -= dp * c0[q];
        const float n1 = sqrtf(c1[0] * c1[0] + c1[1] * c1[1] + c1[2] * c1[2]);
        if (n1 < 1e-6f) { memcpy(vm_base + dst, vm_base + src, 48); continue; }
        for (int q = 0; q < 3; q++) c1[q] /= n1;
        c2[0] = c0[1] * c1[2] - c0[2] * c1[1]; c2[1] = c0[2] * c1[0] - c0[0] * c1[2]; c2[2] = c0[0] * c1[1] - c0[1] * c1[0];
        float q3[3];
        for (int y = 0; y < 3; y++) q3[y] = k[4 * y] * pb[0] + k[4 * y + 1] * pb[1] + k[4 * y + 2] * pb[2] + k[4 * y + 3];
        for (int y = 0; y < 3; y++) {
            r[4 * y] = s0 * c0[y]; r[4 * y + 1] = s0 * c1[y]; r[4 * y + 2] = s0 * c2[y];
            r[4 * y + 3] = q3[y] - (r[4 * y] * pb[0] + r[4 * y + 1] * pb[1] + r[4 * y + 2] * pb[2]);
        }
        if (g_head[i].side >= 0 && g_arm_ok) mul34(r, g_armP[g_head[i].side], o); else memcpy(o, r, sizeof o);
        if (xw < 1.0f) for (int q = 0; q < 12; q++) o[q] = rdf(dst + 4 * (uint32_t)q) * (1.0f - xw) + o[q] * xw;   /* crossfade with the clips' pose */
        for (int q = 0; q < 12; q++) wrf(dst + 4 * (uint32_t)q, o[q]);
    }
}
