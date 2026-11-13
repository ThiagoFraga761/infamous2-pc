/* coop_ally.c - see coop_ally.h and docs/coop/ALLIES.md. C gnu11.
 *
 * Guest addresses below are measured on BCUS98125 01.00 (ALLIES.md tags each one). */
#include "coop_ally.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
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
static int g_rigid_off;   /* PS3RECOMP_COOP_P2_RIGID=1|t: try the head joints' bind offset from the neck (ALLIES.md 10.4: both layouts wrong so far) */
static int g_map_by_name;   /* PS3RECOMP_COOP_P2_JMAP=name: the by-name maps (ALLIES.md 10.3: they crumple the body) */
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
    { const char* rg = getenv("PS3RECOMP_COOP_P2_RIGID"); if (rg && rg[0] == '1') g_rigid_off = 1; if (rg && rg[0] == 't') g_rigid_off = 2; }
    { const char* jm = getenv("PS3RECOMP_COOP_P2_JMAP"); g_map_by_name = jm && !strcasecmp(jm, "name"); }
    { const char* xj = getenv("PS3RECOMP_COOP_P2_XJOINT"); if (xj && atoi(xj) >= 0 && atoi(xj) < 88) g_dop_xsrc = (uint32_t)atoi(xj); }
    const char* k2 = getenv("PS3RECOMP_COOP_P2_SKIN"); const char* k1 = getenv("PS3RECOMP_COOP_P1_SKIN");
    if (k2 && k2[0] && strlen(k2) < sizeof g_k2_name) { snprintf(g_k2_name, sizeof g_k2_name, "%s", k2); g_k2 = K_FIND; }
    if (k1 && k1[0] && strlen(k1) < sizeof g_k1_name) snprintf(g_k1_name, sizeof g_k1_name, "%s", k1);
    if (g_def && g_k2 != K_OFF) { fprintf(stderr, "[coop skin] P2_CHAR=%s wins over P2_SKIN=%s\n", g_def->name, g_k2_name); g_k2 = K_OFF; }
    if (v && v[0] && !g_def && strcasecmp(v, "cole"))
        fprintf(stderr, "[coop ally] PS3RECOMP_COOP_P2_CHAR=%s unknown (cole, zeke, kuo, nix, zeke_classic, kuo_fbi, kuo_prisoner, nix_militia): P2 is Cole\n", v);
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
        fprintf(stderr, "[coop ally] %s's rig lacks some of Cole's %u joints\n", g_def->pack, cnt[1] - first[1]);
        return 0;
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
     * func_00422AA0(0xABB170, id); a locked one would cost a world reload and come back as default */
    { const uint32_t unlock = rd32(rd32(rd32(site + 0x14) + 0x98) + 16 * (uint32_t)i + 0xC);
      if (unlock != 0xFFFFFFFFu && (call(c, 0x00422AA0u, 0xABB170u, unlock, 0) & 0xFF) == 0) {
          fprintf(stderr, "[coop skin] P1 skin %s is locked in this save (unlock %d): not applied\n", nm, (int)unlock); return 1; } }
    fprintf(stderr, "[coop skin] P1 -> %s (file 0x%X): the game's skin change, the world reloads\n", nm, fid);
    call(c, 0x00158A3Cu, site, fid, 0);
    return 0;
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
static uint32_t g_dop, g_dop_cl, g_dop_hero, g_dop_t0, g_dop_log_ms;
static int g_dop_tried, g_dop_logs;
static uint32_t g_cl_seen, g_cl_seen_ms;

static void dop_drop(ppu_context* c, const char* why)
{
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
    } else np = map_by_bind(d, pairs);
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
    if (g_rigid_off && !g_map_by_name && nm == np) {
        const uint32_t ma = rd32(rd32(d + 0x190) + 0x614);
        for (uint32_t i = 0; i < nm; i++) {
            if (!g_map_rigid[i]) continue;
            float bc[12], ba[12], wa[12], o[12];
            rd34(g_cole_model, g_map_cj[i], bc); rd34(ma, g_map_aj[i], ba);
            if (!inv34(ba, wa)) continue;
            mul34(bc, wa, o);
            const uint32_t m = DOP_MAPS + DOP_MAP_SZ * i;
            for (int r = 0; r < 3; r++) {
                if (g_rigid_off == 2) { wrf(m + 0x10 + 16 * r, o[4 * r]); wrf(m + 0x14 + 16 * r, o[4 * r + 1]); wrf(m + 0x18 + 16 * r, o[4 * r + 2]); }
                else { wrf(m + 0x10 + 16 * r, o[r]); wrf(m + 0x14 + 16 * r, o[4 + r]); wrf(m + 0x18 + 16 * r, o[8 + r]); }
                wrf(m + 0x1C + 16 * r, 0.0f);
            }
            wrf(m + 0x40, o[3]); wrf(m + 0x44, o[7]); wrf(m + 0x48, o[11]); wrf(m + 0x4C, 1.0f);
            nrig++;
        }
    }
    fprintf(stderr, "[coop ally] %u head joints on the neck with their bind offset\n", nrig);
    fprintf(stderr, "[coop ally] doppelganger 0x%08X (%s body, parent clone 0x%08X): %u joint maps of %u, %u with a source; wrapped 0x%08X; model inst 0x%08X\n",
            d, g_def->pack, cl, nm, g_cole_nj, src_ok, rd32(d + 0x1CD0), rd32(d + 0x190));
    if (rd32(d + 0x1CD0) != cl || !nm) { wr32(d + 0x2B4, 0); wr32(d + 0x2B0, d + 0x2C0); call(c, 0x001B1AC8u, d, 0, 0); fprintf(stderr, "[coop ally] dop: not wrapped, unspawned\n"); return 0; }
    hide_body(c, cl);
    hide_kit(c, cl);
    return d;
}

static void dop_log(uint32_t cl)
{
    const uint32_t d = g_dop;
    fprintf(stderr, "[coop ally] dop live: clone (%.0f,%.0f,%.0f) body (%.0f,%.0f,%.0f) wrapped 0x%08X slot %d/%d parent 0x%08X\n",
            (double)rdf(cl + 0x90), (double)rdf(cl + 0x94), (double)rdf(cl + 0x98),
            (double)rdf(d + 0x90), (double)rdf(d + 0x94), (double)rdf(d + 0x98),
            rd32(d + 0x1CD0), (int)(int8_t)vm_base[cl + 0x11E], (int)(int8_t)vm_base[d + 0x11E], rd32(d + 0x1C));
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

void coop_ally_tick(struct ppu_context* c, uint32_t hero, uint32_t cl)
{
    if (g_state != A_READY || g_body_full != BODY_DOP) return;
    if (g_dop && hero != g_dop_hero) { g_dop = 0; g_dop_cl = 0; g_dop_tried = 0; }   /* a new world took the old objects */
    if (g_dop && (cl != g_dop_cl || !ok(g_dop, 0x1CF0) || rd32(g_dop) != VT_DOP)) dop_drop(c, cl ? "the clone changed" : "the clone goes");
    if (!cl || !ok(cl, 0x400)) { g_cl_seen = 0; return; }
    if (cl != g_cl_seen) { g_cl_seen = cl; g_cl_seen_ms = ms_now(); g_dop_tried = 0; }
    if (!g_dop) {
        if (g_dop_tried || ms_now() - g_cl_seen_ms < 1500u) return;   /* after the clone has been placed and run a few frames */
        g_dop_tried = 1;
        g_dop = dop_attach(c, cl);
        if (g_dop) { g_dop_cl = cl; g_dop_hero = hero; g_dop_t0 = g_dop_log_ms = ms_now(); g_dop_logs = 0; }
        return;
    }
    if (g_dop_logs < 4 && ms_now() - g_dop_log_ms > 2000u) { g_dop_log_ms = ms_now(); g_dop_logs++; dop_log(cl); }
}
