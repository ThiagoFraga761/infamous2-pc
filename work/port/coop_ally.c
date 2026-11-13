/* coop_ally.c - see coop_ally.h and docs/coop/ALLIES.md. C gnu11.
 *
 * Guest addresses below are measured on BCUS98125 01.00 (ALLIES.md tags each one). */
#include "coop_ally.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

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
static int g_body_full;           /* PS3RECOMP_COOP_P2_BODY=full: +0xA0..+0x247 (node lists, model, bounds, components) from the ally */
static uint32_t g_t0, g_ally_rec, g_ally_model;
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
    /* default "anim": with Cole's clips the NPC rig's SPU pose job never finishes and the game hangs
     * (ALLIES.md 7.1); "model"/"full" only for that experiment */
    g_body_full = b && !strcasecmp(b, "model") ? 0 : b && !strcasecmp(b, "full") ? 1 : 2;
    g_state = g_def ? A_SUBMIT : A_OFF;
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
    if (g_state != A_READY) return 0;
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
    if (g_body_full) memcpy(vm_base + ALLY_REC + 0xA0, vm_base + g_ally_rec + 0xA0, 0x248 - 0xA0);   /* ALLIES.md 2.5 */
    if (g_body_full == 2) wr32(ALLY_REC + 0x24, rd32(g_ally_rec + 0x24));   /* the ally's own animation dictionary */
    if (!g_hero_scale) for (uint32_t o = 0x250; o < 0x25C; o += 4) wr32(ALLY_REC + o, rd32(g_ally_rec + o));   /* ROOT_SCALE */
    g_cell = cell; g_cell_orig = hrec;
    wr32(cell, ALLY_REC);
    fprintf(stderr, "[coop ally] clone spawn from the ally copy 0x%08X (hero file 0x%X, entry cell 0x%08X, body %s)\n", ALLY_REC, fid, cell, g_body_full == 2 ? "anim" : g_body_full ? "full" : "model");
    return 1;
}

void coop_ally_swap_out(void)
{
    if (g_site_swapped) { wr32(g_site_swapped + 0xA8, g_site_idx_orig); g_site_swapped = 0; }
    if (!g_cell) return;
    wr32(g_cell, g_cell_orig);
    g_cell = 0;
}
