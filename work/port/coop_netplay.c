/* coop_netplay.c - network co-op, milestone M1 of docs/coop/NET_V2.md (section 8).
 *
 * Two machines, two worlds. In each world the other player is the clone stream mode builds
 * (site spawn, thaw, ground snap, claim of pad 1 -- all in coop.c); here pad port 1 is fed
 * from the network instead of a second controller:
 *   sender:   the local player's raw port-0 pad (cellPad_host_peek) + the yaw of the view the
 *             stick is measured against + position / velocity / heading / on-ground;
 *   receiver: the newest packet, no interpolation delay; the left stick re-expressed from the
 *             remote camera into the clone's view, plus a pull toward the remote position;
 *             buttons with a minimum hold; a full snap (set_pos, set_HEADING, CStep::vf24,
 *             SNAP_TO_GROUND) when the error is too big, too long, or in height.
 * The pure pieces (rotation, follow, buttons) are coop_follow.c, tested without the game.
 *
 * PS3RECOMP_COOP_MODE=net turns it on; PS3RECOMP_COOP_NET_PAD=0 falls back to the old shadow
 * pad driven by velocity (coop.c clone_motion). Everything here runs on the game thread, from
 * coop.c's puppet_tick, with coop.c's re-entry guard held. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ppu_context.h"
#include "coop_net.h"
#include "coop_follow.h"

extern uint8_t* vm_base;
extern void coop_call_set_pos(ppu_context*);       /* CXo::set_pos 0x46C884, r3 = obj, v2 = {x,y,z,1} */
extern void coop_call_set_heading(ppu_context*);   /* CXo::set_HEADING 0x46EE28, r3 = obj, f1 = yaw */
extern void coop_call_step_reset(ppu_context*);    /* CStep::vf24 0x34B918, r3 = obj */
extern void coop_call_snap_ground(ppu_context*);   /* CSo::SNAP_TO_GROUND 0x4DC1C4, r3 = obj */
/* fork, libs/input/cellPad.c */
extern void cellPad_remote_set(int port, uint16_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry, uint32_t now_ms);
extern int  cellPad_host_peek(int port, uint16_t* buttons, uint8_t* lx, uint8_t* ly, uint8_t* rx, uint8_t* ry);

/* ---- guest layout (one block) ---------------------------------------------- */
#define NP_PAD0        0xA058D0u   /* pad port 0 */
#define NP_PAD1        0xA05F60u   /* pad port 1 */
#define NP_PAD_VIEW    0x67Cu      /* pad: first view registered on the pad, 0 = none */
#define NP_DEF_VIEW    0xA32EB8u   /* [render mgr+0xC238]: the default view */
#define NP_VT_CVIEW    0x8F0FD0u
#define NP_VIEW_FWD    0x70u       /* view: forward vector; func_0018A824 angles the stick against atan2(+0x74, +0x70) */
#define NP_OBJ_POS     0x90u       /* obj: x, y, z, 1.0 */
#define NP_OBJ_ROW0    0xB0u       /* obj: world matrix row 0; heading = atan2(+0xB4, +0xB0) (func_005DA930) */
#define NP_OBJ_GROUND  0x390u      /* obj: ground object, 0 = in the air */
#define NP_OBJ_JOYID   0x2BCu      /* character: pad port it reads, -1 none */

static int np_ok(uint32_t ea, uint32_t n) { return vm_base && ea >= 0x10000u && ea + n > ea && ea + n <= 0xC0000000u; }
static uint32_t np_rd32(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }
static float np_rdf(uint32_t ea) { uint32_t u = np_rd32(ea); float f; memcpy(&f, &u, 4); return f; }
static float np_pos(uint32_t o, int i) { return np_rdf(o + NP_OBJ_POS + 4u * (uint32_t)i); }
static float np_heading(uint32_t o) { return atan2f(np_rdf(o + NP_OBJ_ROW0 + 4), np_rdf(o + NP_OBJ_ROW0)); }

/* the view a pad's stick is measured against: the pad's own, else the default one */
static uint32_t np_view_of(uint32_t pad)
{
    uint32_t v = np_rd32(pad + NP_PAD_VIEW);
    if (!v) v = np_rd32(NP_DEF_VIEW);
    return np_ok(v, 0x80) && np_rd32(v) == NP_VT_CVIEW ? v : 0;
}
static int np_cam_yaw(uint32_t pad, float* yaw)
{
    const uint32_t v = np_view_of(pad);
    if (!v) return 0;
    const float fx = np_rdf(v + NP_VIEW_FWD), fy = np_rdf(v + NP_VIEW_FWD + 4);
    if (!isfinite(fx) || !isfinite(fy) || fx * fx + fy * fy < 1e-6f) return 0;
    *yaw = atan2f(fy, fx);
    return 1;
}

/* ---- switch ----------------------------------------------------------------- */
static int g_np = -1;
int coop_netplay_on(void)
{
    if (g_np < 0) {
        const char* m = getenv("PS3RECOMP_COOP_MODE");
        const char* p = getenv("PS3RECOMP_COOP_NET_PAD");
        g_np = m && !strcmp(m, "net") && !(p && p[0] == '0');
        if (g_np) {
            fprintf(stderr, "[coop net] M1: the remote player drives the clone through pad port 1 (input + position follow, snap over %.0f cm)\n", COOP_FOLLOW_SNAP_FAR);
            const char* fp = getenv("PS3RECOMP_PAD_FIRST_PORT");
            if (fp && fp[0] == '1') fprintf(stderr, "[coop net] WARNING: PS3RECOMP_PAD_FIRST_PORT=1 puts this machine's pad on port 1, which the network now owns: unset it\n");
        }
    }
    return g_np;
}

/* ---- sender ----------------------------------------------------------------- */
static struct {
    uint32_t hero; int have; uint32_t ms; float x, y, z, vx, vy, vz;
    uint16_t seq; float yaw; int have_yaw;
    /* camera check: does stick-through-view+0x70 point where the hero then runs? */
    double err_sum, err_abs; uint32_t err_n, log_ms;
} g_tx;

void coop_netplay_publish(uint32_t hero)
{
    if (!hero || !np_ok(hero, 0x400)) return;
    const uint32_t now = coop_net_now_ms();
    if (hero != g_tx.hero) { g_tx.hero = hero; g_tx.have = 0; g_tx.vx = g_tx.vy = g_tx.vz = 0; }   /* new world */
    const float x = np_pos(hero, 0), y = np_pos(hero, 1), z = np_pos(hero, 2);
    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) return;
    /* velocity: per-frame difference, smoothed (EMA ~4 frames); a jump of 20 m is a respawn, not speed */
    if (!g_tx.have) { g_tx.have = 1; g_tx.ms = now; g_tx.x = x; g_tx.y = y; g_tx.z = z; }
    else if (now - g_tx.ms >= 8u) {
        const float dt = (float)(now - g_tx.ms) / 1000.0f;
        const float dx = x - g_tx.x, dy = y - g_tx.y, dz = z - g_tx.z;
        if (dx * dx + dy * dy + dz * dz > 2000.0f * 2000.0f || dt > 0.5f) g_tx.vx = g_tx.vy = g_tx.vz = 0;
        else { g_tx.vx += 0.3f * (dx / dt - g_tx.vx); g_tx.vy += 0.3f * (dy / dt - g_tx.vy); g_tx.vz += 0.3f * (dz / dt - g_tx.vz); }
        g_tx.ms = now; g_tx.x = x; g_tx.y = y; g_tx.z = z;
    }
    uint16_t b = 0; uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
    cellPad_host_peek(0, &b, &lx, &ly, &rx, &ry);
    { float yw; if (np_cam_yaw(NP_PAD0, &yw)) { g_tx.yaw = yw; g_tx.have_yaw = 1; } }

    coop_state s; memset(&s, 0, sizeof s);
    s.x = x; s.y = y; s.z = z; s.vx = g_tx.vx; s.vy = g_tx.vy; s.vz = g_tx.vz;
    s.heading = np_heading(hero);
    if (!isfinite(s.heading)) s.heading = 0;
    s.flags = np_rd32(hero + NP_OBJ_GROUND) ? 0 : COOP_FLAG_AIRBORNE;
    s.buttons = b;
    s.stick_x = coop_u8_to_i8(lx); s.stick_y = coop_u8_to_i8(ly);
    s.rstick_x = coop_u8_to_i8(rx); s.rstick_y = coop_u8_to_i8(ry);
    s.cam_yaw = g_tx.yaw;
    s.input_seq = ++g_tx.seq;
    coop_net_publish(&s);

    /* the read of view+0x70 checked against the hero: running with the stick held, the stick
     * taken through the camera must point along the velocity */
    float sx, sy; coop_stick_from_i8(s.stick_x, s.stick_y, &sx, &sy);
    const float sp2 = g_tx.vx * g_tx.vx + g_tx.vy * g_tx.vy;
    if (g_tx.have_yaw && sx * sx + sy * sy > 0.6f * 0.6f && sp2 > 300.0f * 300.0f) {
        float wx, wy; coop_stick_to_world(sx, sy, g_tx.yaw, &wx, &wy);
        const float e = coop_angle_wrap(atan2f(g_tx.vy, g_tx.vx) - atan2f(wy, wx));
        g_tx.err_sum += e; g_tx.err_abs += fabsf(e); g_tx.err_n++;
    }
    if (now - g_tx.log_ms >= 10000u && g_tx.err_n >= 30) {
        g_tx.log_ms = now;
        fprintf(stderr, "[coop net] cam check: stick through view+0x70 vs hero velocity: mean |err| %.0f deg, mean %+.0f deg over %u frames (near 0 = the yaw read is right)\n",
                g_tx.err_abs / g_tx.err_n * 57.29578, g_tx.err_sum / g_tx.err_n * 57.29578, g_tx.err_n);
        g_tx.err_sum = g_tx.err_abs = 0; g_tx.err_n = 0;
    }
}

/* ---- receiver --------------------------------------------------------------- */
static coop_follow_t g_fol;
static coop_btn_t g_btn;
static int g_fed, g_init;
static uint32_t g_log_ms, g_ticks;
static uint32_t g_clone;
/* set_HEADING's angle against the heading read back: read = sign * asked + off, measured once */
static int g_hmap = 0;   /* 0 not yet, 1 known, -1 not usable */
static float g_hsign = 1.0f, g_hoff;

static void np_set_pos(ppu_context* c, uint32_t o, float x, float y, float z)
{
    const float p[4] = { x, y, z, 1.0f };
    uint8_t* v = (uint8_t*)&c->vr[2];
    for (int i = 0; i < 4; i++) { uint32_t u; memcpy(&u, &p[i], 4); v[4*i] = u >> 24; v[4*i+1] = u >> 16; v[4*i+2] = u >> 8; v[4*i+3] = u; }
    c->gpr[3] = o;
    coop_call_set_pos(c);
}
static float np_set_heading(ppu_context* c, uint32_t o, float a)
{
    ppu_context saved = *c;
    c->gpr[3] = o; c->fpr[1] = (double)a;
    coop_call_set_heading(c);
    *c = saved;
    return np_heading(o);
}

static void np_snap(ppu_context* c, uint32_t cl, float x, float y, float z, float heading, int grounded, int why, float exy, float ez)
{
    static const char* WHY[4] = { "-", "far", "held off", "height" };
    const float bx = np_pos(cl, 0), by = np_pos(cl, 1), bz = np_pos(cl, 2);
    ppu_context saved = *c;
    np_set_pos(c, cl, x, y, grounded ? z + 50.0f : z);
    *c = saved;
    if (!g_hmap) {   /* once: two probes tell how set_HEADING's angle maps onto the matrix */
        const float m0 = np_set_heading(c, cl, 0.0f), m1 = np_set_heading(c, cl, 1.5707963f);
        const float d = coop_angle_wrap(m1 - m0);
        if (fabsf(d - 1.5707963f) < 0.2f) { g_hsign = 1.0f; g_hmap = 1; }
        else if (fabsf(d + 1.5707963f) < 0.2f) { g_hsign = -1.0f; g_hmap = 1; }
        else g_hmap = -1;
        g_hoff = m0;
        fprintf(stderr, "[coop net] heading map: set_HEADING(0) reads %.3f, (pi/2) reads %.3f -> %s (sign %+.0f, offset %.3f rad)\n",
                m0, m1, g_hmap > 0 ? "used" : "not a rotation about z: heading left alone", g_hsign, g_hoff);
    }
    float hr = NAN;
    if (g_hmap > 0 && isfinite(heading)) hr = np_set_heading(c, cl, g_hsign * coop_angle_wrap(heading - g_hoff));
    c->gpr[3] = cl; coop_call_step_reset(c); *c = saved;
    if (grounded) { c->gpr[3] = cl; coop_call_snap_ground(c); *c = saved; }
    fprintf(stderr, "[coop net] snap (%s, err xy %.0f z %.0f): clone (%.0f,%.0f,%.0f) -> (%.0f,%.0f,%.0f) heading %.2f (read %.2f) ground 0x%08X | snaps far %u held %u height %u\n",
            WHY[why & 3], exy, ez, bx, by, bz, np_pos(cl, 0), np_pos(cl, 1), np_pos(cl, 2), heading, hr,
            np_rd32(cl + NP_OBJ_GROUND), g_fol.snaps[COOP_SNAP_FAR], g_fol.snaps[COOP_SNAP_MID], g_fol.snaps[COOP_SNAP_Z]);
}

/* once per tick on the game thread, after the clone exists; cl = the clone */
void coop_netplay_tick(ppu_context* c, uint32_t hero, uint32_t cl)
{
    (void)hero;
    if (!g_init) { g_init = 1; coop_follow_init(&g_fol); coop_btn_init(&g_btn); }
    if (!cl || !np_ok(cl, 0x400)) return;
    if (cl != g_clone) {   /* a new world made a new clone: timers and the heading map start over */
        if (g_clone) fprintf(stderr, "[coop net] new clone 0x%08X (was 0x%08X): follow state reset\n", cl, g_clone);
        g_clone = cl; coop_follow_init(&g_fol); coop_btn_init(&g_btn); g_hmap = 0;
    }
    if ((int32_t)np_rd32(cl + NP_OBJ_JOYID) != 1) return;   /* not on pad 1 yet: coop.c claims it */
    const uint32_t now = coop_net_now_ms();
    g_ticks++;
    coop_state rs; memset(&rs, 0, sizeof rs); uint32_t age = 0;
    const int have = coop_net_latest(&rs, now, &age, NULL) && age <= 1000u;

    float yaw_local = 0.0f;
    const int have_local_yaw = np_cam_yaw(NP_PAD1, &yaw_local);
    coop_follow_in in; memset(&in, 0, sizeof in);
    in.now_ms = now; in.have = have;
    in.cx = np_pos(cl, 0); in.cy = np_pos(cl, 1); in.cz = np_pos(cl, 2);
    float rsx = 0, rsy = 0;
    if (have) {
        const float e = (float)(age < 250u ? age : 250u) / 1000.0f;
        in.tx = rs.x + rs.vx * e; in.ty = rs.y + rs.vy * e; in.tz = rs.z + rs.vz * e;
        in.remote_grounded = !(rs.flags & COOP_FLAG_AIRBORNE);
        coop_stick_from_i8(rs.stick_x, rs.stick_y, &rsx, &rsy);
        if (have_local_yaw) coop_stick_rotate(rsx, rsy, rs.cam_yaw, yaw_local, &in.sx, &in.sy);
        else { in.sx = rsx; in.sy = rsy; }
        in.yaw = have_local_yaw ? yaw_local : rs.cam_yaw;
    }
    coop_follow_out out;
    coop_follow_step(&g_fol, &in, &out);
    const uint16_t btn = coop_btn_step(&g_btn, have ? rs.buttons : 0, have ? age : 0xFFFFFFFFu, now);

    if (have || g_fed) {   /* once fed, the port stays ours: neutral while the link is quiet */
        uint8_t lx = 128, ly = 128;
        coop_stick_to_u8(out.sx, out.sy, &lx, &ly);
        const uint8_t rx = have ? (uint8_t)(128 + rs.rstick_x) : 128, ry = have ? (uint8_t)(128 + rs.rstick_y) : 128;
        cellPad_remote_set(1, btn, lx, ly, rx, ry, now);
        if (!g_fed) { g_fed = 1; fprintf(stderr, "[coop net] pad 1 fed from the network (remote yaw %.2f, local view yaw %s%.2f)\n", rs.cam_yaw, have_local_yaw ? "" : "(none) ", yaw_local); }
    }
    if (out.snap) np_snap(c, cl, in.tx, in.ty, in.tz, rs.heading, in.remote_grounded, out.snap, out.exy, out.ez);

    if (now - g_log_ms >= 2000u) {
        g_log_ms = now;
        coop_net_stat_t st; coop_net_stats(&st);
        fprintf(stderr, "[coop net] %s age %u ms rtt %d lost %llu | remote (%.0f,%.0f,%.0f) %s v %.0f yaw %.2f | clone view yaw %.2f | stick %+.2f,%+.2f -> %+.2f,%+.2f btn 0x%04X | err xy %.0f z %.0f | snaps far %u held %u height %u | ticks %u\n",
                have ? "link" : "NO LINK", have ? age : 0u, (int)st.rtt_ms, (unsigned long long)st.lost,
                have ? rs.x : 0.0f, have ? rs.y : 0.0f, have ? rs.z : 0.0f, have && (rs.flags & COOP_FLAG_AIRBORNE) ? "air" : "ground",
                have ? sqrtf(rs.vx * rs.vx + rs.vy * rs.vy) : 0.0f, have ? rs.cam_yaw : 0.0f, yaw_local,
                rsx, rsy, out.sx, out.sy, btn, out.exy, out.ez,
                g_fol.snaps[COOP_SNAP_FAR], g_fol.snaps[COOP_SNAP_MID], g_fol.snaps[COOP_SNAP_Z], g_ticks);
        g_ticks = 0;
    }
}

