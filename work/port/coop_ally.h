/*
 * coop_ally.h - P2 as one of Cole's allies (Zeke, Kuo, Nix) instead of a second Cole
 * (docs/coop/ALLIES.md). Off unless PS3RECOMP_COOP_P2_CHAR (or settings.ini [coop]
 * p2_char) names an ally; "cole" or unset leaves the clone exactly as before.
 *
 * Path (a) of ALLIES.md: the clone stays the CHero the hero site spawns (pad, powers,
 * camera, skills untouched); only its body comes from the ally. The ally's character
 * pack is asked for through the game's own slot-spec queue (0xA250F8), and the clone
 * is spawned from a copy of the hero record whose model (+0x110) and ROOT_SCALE
 * (+0x250) are the ally's. Every NPC rig, the allies' included, is Cole's 88 joints
 * plus one (measured on the packs), so Cole's clips find every joint they name.
 *
 * A clone spawned with the ally's model hangs (Cole's clips on the NPC rig, ALLIES.md 7) or stands
 * in T-pose (the ally's clips, which Cole's skills do not ask for). So by default the clone stays
 * Cole, hidden, and the ally's model rides on it as a CDoppelganger copying its pose (ALLIES.md 10).
 *
 * All of it runs on the game thread, from puppet_tick and make_site_clone.
 */
#ifndef COOP_ALLY_H
#define COOP_ALLY_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ppu_context;

/* ---- pure (no guest memory) ---- */

typedef struct coop_ally_def {
    const char* name;     /* what PS3RECOMP_COOP_P2_CHAR takes */
    const char* pack;     /* the character pack (<pack>.xpps), for the log */
    uint32_t    sym;      /* the character's symbol: catalog key and proxy-file id */
} coop_ally_def;

/* The ally a P2_CHAR value names, or NULL for "cole", empty, NULL or unknown. */
const coop_ally_def* coop_ally_lookup(const char* name);

/* 1 when every joint symbol of `want` (n_want) is among `have` (n_have). */
int coop_ally_joints_cover(const uint32_t* have, uint32_t n_have, const uint32_t* want, uint32_t n_want);

/* ---- game side ---- */

/* Once a frame, before the clone is made. Returns 1 when the clone may be spawned now:
 * the feature is off, the ally's pack is in and its record checked, or it gave up (the
 * clone is then Cole). Returns 0 while the pack is still loading. */
int coop_ally_ready(struct ppu_context* c, uint32_t hero);
/* P1's skin without any co-op session (PS3RECOMP_COOP_P1_SKIN alone): lists the hero site's skins once, then
 * asks the game for the one named. 1 = nothing to wait for, 0 = the world is reloading with the new skin. */
int coop_ally_solo_skin(struct ppu_context* c, uint32_t hero);

/* ---- the F1 menu's Skins page: P1's skin while the game runs ----
 * The game thread keeps a snapshot of the hero site's skin table (name, unlocked in this save, worn now) and takes
 * requests from the UI thread: the game's own change, which reloads the world in place (2-3 s of black, Cole stays
 * where he is). A locked skin is refused, as the game does, unless PS3RECOMP_COOP_P1_SKIN_FORCE=1 (tests). */
typedef struct coop_skin_info { char name[24]; int open; int current; } coop_skin_info;
enum { SKIN_IDLE = 0, SKIN_ASKED, SKIN_CHANGING, SKIN_LOCKED, SKIN_UNKNOWN, SKIN_SAME };
int  coop_skins_snapshot(coop_skin_info* out, int cap);     /* count; 0 = no hero yet (loading) */
void coop_skin_request(const char* name);                   /* UI thread */
int  coop_skin_state(char* name, size_t cap);               /* SKIN_*, and the skin it is about */
void coop_skins_tick(struct ppu_context* c, uint32_t hero); /* game thread, once a frame */

/* Around make_site_clone's func_00158998: point the hero file's entry 0 at the ally copy
 * of the hero record, then put it back. swap_in returns 1 when it swapped. */
int  coop_ally_swap_in(struct ppu_context* c, uint32_t site, uint32_t hero);
void coop_ally_swap_out(void);

/* Once a frame from puppet_tick, before the teardown (cl = the clone, 0 when it is gone): with
 * PS3RECOMP_COOP_P2_BODY=dop (the default) the ally's body is a CDoppelganger that follows the hidden
 * Cole clone's pose (ALLIES.md 10); made once per clone, unspawned when the clone goes. */
void coop_ally_tick(struct ppu_context* c, uint32_t hero, uint32_t cl);

/* Once a frame after the world update, before drawing (coop.c's render-driver hook): the ally body's head
 * joints take Cole's neck skin matrix (ALLIES.md 10.8). No guest calls. */
void coop_ally_frame(void);

#ifdef __cplusplus
}
#endif

#endif
