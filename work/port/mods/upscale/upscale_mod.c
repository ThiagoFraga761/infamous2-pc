/* The temporal upscaler mod's core: the camera of each frame, the projection
 * jitter, and the per-frame record the Vulkan side (upscale_vk.c) turns into
 * motion vectors and hands to FSR 2 / DLSS / XeSS. docs/UPSCALERS.md.
 *
 * Camera. inFAMOUS 2 produces no motion vectors, so they are reprojected
 * from the depth buffer and two cameras. The camera is the default view's
 * CView ([0xA32EB8], vtable 0x8F0FD0; docs/coop/SPLIT_SCREEN.md): rows at
 * +0x70/+0x80/+0x90 are its axes in the world and +0xA0 the eye (the frame
 * func_004415E0 projects through), +0xF0 the 4x4 projection SetFov builds
 * from the tangents at +0x2A8/+0x2AC. It is read on the guest thread when
 * the game asks for the flip, and the snapshot's slot rides with that flip
 * through the FIFO (cellGcmSys.c, marker bits 3/6/7), so the drain pairs
 * each frame with the camera it was drawn with whatever the backlog.
 *
 * Jitter. Draws into the scene's depth buffer at the scene's size get a
 * sub-pixel offset in the NDC translation every translated vertex program
 * ends with (rsx_draw_engine.c, xf[4..5]): exactly a projection jitter. A
 * Halton(2,3) sequence, FSR 2's phase count for the ratio. Flat draws (the
 * HUD, the post passes, the composite) never touch that depth buffer at that
 * size, so they are left alone.
 */
#include "upscale_mod.h"
#include "upscale_internal.h"
#include "rsx_upscale_hooks.h"
#include "upscale_math.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t* vm_base;
extern int cellGcm_flip_split_view(void);

ups_config g_ups_cfg;

/* ---- guest memory -------------------------------------------------------- */
static int g_ok(uint32_t ea, uint32_t n) { return vm_base && ea >= 0x10000u && ea + n > ea && ea + n <= 0xC0000000u; }
static uint32_t g_rd32(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }
static float g_rdf(uint32_t ea) { uint32_t u = g_rd32(ea); float f; memcpy(&f, &u, 4); return f; }

#define UPS_DEF_VIEW 0xA32EB8u    /* [render manager + 0xC238]: the default view */
#define UPS_VT_CVIEW 0x8F0FD0u

/* ---- the camera, per guest flip (guest thread) ----------------------------- */
typedef struct {
    uint32_t seq;         /* guest flips asked for when this was taken */
    int      ok;
    m4       world_to_clip;
    double   z_a, z_b, z_s;   /* clip z = z_a * depth + z_b, w = z_s * depth (column form) */
    float    tan_y;
    double   eye[3];
    float    axis[3][3];  /* the axis rows as the guest stores them, for the log */
    uint32_t view;
} ups_cam;

static ups_cam s_cam[8];
static uint32_t s_cam_seq;              /* guest thread only */
static volatile uint32_t s_cam_pub;     /* last seq published (release) */
static volatile uint32_t s_drain_tag = 0xFFFFFFFFu;
static volatile int s_said_layout;

/* Which axis row of the CView frame is the projection's x, y and z, and
 * with which sign: "s0,s1,s2" with each entry an optionally negated row
 * index (PS3RECOMP_TU_VIEW_AXES). Measured in the city, the camera orbiting
 * Cole: row 0 points from the eye at what it orbits (forward), row 2 is the
 * world's up (z), row 1 the other horizontal, to the left -- and the
 * projection at +0xF0 takes (right, up, forward) with w = forward. So
 * x = -row 1, y = row 2, z = row 0: "-1,2,0". */
static int s_axes_src[3] = { 1, 2, 0 }, s_axes_sign[3] = { -1, 1, 1 };
static void ups_view_axes(const char* e)
{
    int src[3], sign[3], used = 0;
    for (int i = 0; i < 3; i++) {
        while (e && (*e == ',' || *e == ' ')) e++;
        if (!e || !*e) return;
        sign[i] = 1;
        if (*e == '-') { sign[i] = -1; e++; } else if (*e == '+') e++;
        if (*e < '0' || *e > '2') return;
        src[i] = *e++ - '0';
        used |= 1 << src[i];
    }
    if (used != 7) return;
    for (int i = 0; i < 3; i++) { s_axes_src[i] = src[i]; s_axes_sign[i] = sign[i]; }
}

/* The camera as the frame is prepared: CView::SetFov runs for each view
 * about to be drawn (port/ppu_native.cpp g_port_view_prepared), after the
 * camera has moved for that frame and before its draws are built. The flip
 * that follows takes this snapshot rather than reading the view then, when
 * the game may already have moved it for the next frame
 * (PS3RECOMP_TU_CAM_AT=setfov). Measured: SetFov does not run every frame
 * for the default view, so the snapshot goes stale; the flip is the default. */
static struct { float raw[16], pm[16]; uint32_t view; volatile uint32_t seq; } s_prep;
static int s_cam_at_flip, s_cam_ticks;
extern void (*volatile g_port_view_prepared)(uint32_t view);
static void ups_view_prepared(uint32_t v)
{
    if (!g_ok(UPS_DEF_VIEW, 4) || v != g_rd32(UPS_DEF_VIEW) || !g_ok(v, 0x300)) return;
    for (int i = 0; i < 16; i++) { s_prep.raw[i] = g_rdf(v + 0x70 + 4u * i); s_prep.pm[i] = g_rdf(v + 0xF0 + 4u * i); }
    s_prep.view = v;
    __atomic_add_fetch(&s_prep.seq, 1u, __ATOMIC_RELEASE);
}

static uint32_t ups_guest_flip(void)
{
    const uint32_t seq = ++s_cam_seq;
    ups_cam* c = &s_cam[seq & 7u];
    c->ok = 0;
    c->seq = seq;
    const uint32_t v = g_ok(UPS_DEF_VIEW, 4) ? g_rd32(UPS_DEF_VIEW) : 0;
    if (v && g_ok(v, 0x300) && g_rd32(v) == UPS_VT_CVIEW) {
        float raw[16], rows[16], pm[16];
        if (!s_cam_at_flip && __atomic_load_n(&s_prep.seq, __ATOMIC_ACQUIRE) && s_prep.view == v) {
            memcpy(raw, s_prep.raw, sizeof raw);
            memcpy(pm, s_prep.pm, sizeof pm);
        } else {
            for (int i = 0; i < 16; i++) { raw[i] = g_rdf(v + 0x70 + 4u * i); pm[i] = g_rdf(v + 0xF0 + 4u * i); }
        }
        /* The game moves the camera at its own tick, the flips come faster
         * (several flips show the same camera), and what a flip shows can be
         * the tick before the one the view holds by then: keep the distinct
         * cameras and hand this flip the one PS3RECOMP_TU_CAM_TICKS back. */
        if (s_cam_ticks) {
            static float hist[4][32];
            static uint32_t nh;
            if (!nh || memcmp(hist[(nh - 1u) & 3u], raw, sizeof raw) || memcmp(hist[(nh - 1u) & 3u] + 16, pm, sizeof pm)) {
                memcpy(hist[nh & 3u], raw, sizeof raw);
                memcpy(hist[nh & 3u] + 16, pm, sizeof pm);
                nh++;
            }
            const uint32_t back = (uint32_t)s_cam_ticks < nh ? (uint32_t)s_cam_ticks : nh - 1u;
            memcpy(raw, hist[(nh - 1u - back) & 3u], sizeof raw);
            memcpy(pm, hist[(nh - 1u - back) & 3u] + 16, sizeof pm);
        }
        /* The frame's axis rows in the order (and sign) the projection takes
         * them (PS3RECOMP_TU_VIEW_AXES, ups_view_axes). */
        memcpy(rows, raw, sizeof rows);
        for (int r = 0; r < 3; r++)
            for (int col = 0; col < 4; col++)
                rows[r * 4 + col] = (float)s_axes_sign[r] * raw[s_axes_src[r] * 4 + col];
        double z[3];
        int k = -1;
        if (ups_camera_from_cview(rows, pm, &c->world_to_clip, z, &k)) {
            c->z_a = z[0]; c->z_b = z[1]; c->z_s = z[2];
            c->tan_y = g_rdf(v + 0x2AC);
            for (int i = 0; i < 3; i++) {
                c->eye[i] = rows[12 + i];
                for (int k = 0; k < 3; k++) c->axis[k][i] = raw[k * 4 + i];
            }
            c->view = v;
            c->ok = 1;
            if (!s_said_layout) {
                s_said_layout = 1;
                fprintf(stderr, "[upscale] camera: CView 0x%08X, projection %s-vector, depth is view axis %d; "
                        "P x %.4f (1/tan_x %.4f) y %.4f (1/tan_y %.4f), z %.5f %.5f, w %.1f | eye (%.1f, %.1f, %.1f)\n",
                        v, (k >> 4) ? "column" : "row", k & 15,
                        pm[0], 1.0 / g_rdf(v + 0x2A8), pm[5], 1.0 / g_rdf(v + 0x2AC),
                        z[0], z[1], z[2], rows[12], rows[13], rows[14]);
            }
        } else if (!s_said_layout) {
            s_said_layout = 1;
            fprintf(stderr, "[upscale] camera: the projection at CView+0xF0 does not look like a perspective "
                    "(%.4f %.4f %.4f %.4f / %.4f %.4f %.4f %.4f / %.4f %.4f %.4f %.4f / %.4f %.4f %.4f %.4f): no camera motion\n",
                    pm[0], pm[1], pm[2], pm[3], pm[4], pm[5], pm[6], pm[7], pm[8], pm[9], pm[10], pm[11],
                    pm[12], pm[13], pm[14], pm[15]);
        }
    }
    __atomic_store_n(&s_cam_pub, seq, __ATOMIC_RELEASE);
    return seq & 7u;
}

static void ups_drain_flip(uint32_t tag)
{
    __atomic_store_n(&s_drain_tag, tag & 7u, __ATOMIC_RELEASE);
}

/* The snapshot for the frame the drain just finished: by its flip's tag (and
 * the configured lag), else the newest. 0 when there is none. */
static int ups_cam_for_frame(ups_cam* out)
{
    const uint32_t pub = __atomic_load_n(&s_cam_pub, __ATOMIC_ACQUIRE);
    if (!pub) return 0;
    const uint32_t tag = __atomic_load_n(&s_drain_tag, __ATOMIC_ACQUIRE);
    uint32_t seq = pub;
    if (tag != 0xFFFFFFFFu) {
        /* The newest published seq with that tag: the flip in flight is at
         * most a few behind the guest, well under 8. */
        seq = pub - ((pub - tag) & 7u);
    }
    seq -= (uint32_t)g_ups_cfg.cam_lag;
    const ups_cam* c = &s_cam[seq & 7u];
    ups_cam tmp;
    memcpy(&tmp, c, sizeof tmp);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (tmp.seq != seq || !tmp.ok) return 0;
    *out = tmp;
    return 1;
}

/* ---- the frame record ring (drain -> Vulkan) ------------------------------ */
#define UPS_RING 8u
static ups_frame s_ring[UPS_RING];
static volatile uint32_t s_ring_w, s_ring_r;
static volatile uint32_t s_ring_drops;   /* records dropped unread: the Vulkan side fell 8 presents behind */

void ups_frame_push(const ups_frame* f)
{
    const uint32_t w = __atomic_load_n(&s_ring_w, __ATOMIC_RELAXED);
    const uint32_t r = __atomic_load_n(&s_ring_r, __ATOMIC_ACQUIRE);
    if (w - r >= UPS_RING) {   /* drop the oldest */
        __atomic_store_n(&s_ring_r, r + 1u, __ATOMIC_RELEASE);
        __atomic_add_fetch(&s_ring_drops, 1u, __ATOMIC_RELAXED);
    }
    s_ring[w % UPS_RING] = *f;
    __atomic_store_n(&s_ring_w, w + 1u, __ATOMIC_RELEASE);
}

int ups_frame_pop(ups_frame* f)
{
    const uint32_t r = __atomic_load_n(&s_ring_r, __ATOMIC_RELAXED);
    const uint32_t w = __atomic_load_n(&s_ring_w, __ATOMIC_ACQUIRE);
    if (r == w) return 0;
    *f = s_ring[r % UPS_RING];
    __atomic_store_n(&s_ring_r, r + 1u, __ATOMIC_RELEASE);
    return 1;
}

static volatile uint32_t s_render_w, s_render_h, s_out_w, s_out_h;
void ups_set_render_size(uint32_t w, uint32_t h, uint32_t dw, uint32_t dh)
{
    __atomic_store_n(&s_render_w, w, __ATOMIC_RELAXED);
    __atomic_store_n(&s_render_h, h, __ATOMIC_RELAXED);
    __atomic_store_n(&s_out_w, dw, __ATOMIC_RELAXED);
    __atomic_store_n(&s_out_h, dh, __ATOMIC_RELAXED);
}

/* ---- the camera from the frame's own draws ---------------------------------
 * The scene draws' vertex programs, run on the CPU for four unit positions
 * (rsx_ups_draw.eval_pos), give each draw's object-to-clip matrix WVP as the
 * GPU used it this very frame. For an object that did not move, WVP_prev *
 * WVP_now^-1 is the camera's reprojection whatever its own matrix -- even
 * camera-relative, the object's translation cancels out. Many draws give one
 * candidate each; the moving ones (Cole, cars) disagree, so the candidate
 * nearest all the others (the medoid, on a few test points) is the camera.
 * Frame-synced by construction: no guest memory, no timing. */
#define UPS_WVP_MAX 256
typedef struct {
    uint64_t key, key2, prog, base; m4 m;
    /* Sampled when the draw moved unlike last frame's camera: its vertices'
     * clip positions now, for its screen region. */
    uint32_t ns; float clip[32][4];
    uint8_t  vsamp;   /* clip[] holds vertices sampled for mode 2 (every frame for movers) */
} ups_wvp;
static float s_last_cam[16];   /* last frame's camera reprojection, for "moved on its own?" */
static int s_have_last_cam;
/* PS3RECOMP_TU_OBJECT_MV: objects' own motion. 1 by their matrices (cars, props: WVP unlike the
 * camera's); 2 also by their vertices (characters skinned on the SPU: the matrix is the camera's, the
 * motion is in the buffer -- 12 to 32 of the draw's vertices this frame against the same ones last
 * frame, after the camera's motion). */
static int s_obj_mv = 0;

static ups_wvp s_wvp[2][UPS_WVP_MAX];
static uint32_t s_nwvp[2], s_wcur;
static uint64_t s_wvp_seen, s_wvp_nonlin, s_wvp_by_key, s_wvp_by_key2;
/* Diagnostics of the "moved on its own" test: compared, over 0.001/0.004/0.02/0.1
 * NDC, sampled (3+ vertices), and the largest difference seen. */
static uint64_t s_od_cmp, s_od_over[4], s_od_sampled, s_od_nosample;
static double s_od_max;
static uint64_t s_od_max_prog;
static float s_od_max_at[2];
/* The previous frame's entry for this draw: the same key, else the only
 * one with the same program and count (a buffer rewritten every frame). */
static const ups_wvp* ups_wvp_prev(const ups_wvp* w, uint32_t prev)
{
    const ups_wvp* by2 = NULL;
    int n2 = 0;
    for (uint32_t j = 0; j < s_nwvp[prev]; j++) {
        const ups_wvp* p = &s_wvp[prev][j];
        if (p->key == w->key) return p;
        if (w->key2 && p->key2 == w->key2) { by2 = p; n2++; }
    }
    return n2 == 1 ? by2 : NULL;
}

/* Where five test points (guest NDC) land through a reprojection, flattened. */
static int ups_probe(const double* m, double out[10])
{
    static const double T[5][3] = { { -0.5, -0.5, 0.5 }, { 0.5, -0.5, 0.5 }, { 0.0, 0.0, 0.9 }, { -0.5, 0.5, 0.99 }, { 0.5, 0.5, 0.2 } };
    for (int t = 0; t < 5; t++) {
        double p[4];
        for (int r = 0; r < 4; r++) p[r] = m[r] * T[t][0] + m[4 + r] * T[t][1] + m[8 + r] * T[t][2] + m[12 + r];
        if (!(p[3] > 1e-9) || !isfinite(p[0]) || !isfinite(p[1])) return 0;
        out[t * 2] = p[0] / p[3]; out[t * 2 + 1] = p[1] / p[3];
    }
    return 1;
}
/* The largest difference between two probe sets, in NDC. */
static double ups_probe_diff(const double a[10], const double b[10])
{
    double d = 0.0;
    for (int k = 0; k < 10; k++) d = fmax(d, fabs(a[k] - b[k]));
    return d;
}
static int s_cam_src_wvp = 1;
static int s_zkeep = 1;      /* PS3RECOMP_TU_ZKEEP=0: the depth as it stands at the present (A/B) */

/* Which draws to read (each costs five runs of its vertex program on the
 * CPU, on the drain thread): the first 48 of the frame, for the camera;
 * every draw whose program has moved on its own before (characters, cars);
 * and a rotating slice of the rest, so a new mover is found within a few
 * dozen frames. */
#define UPS_MOVER_PROGS 64
static uint64_t s_mover_prog[UPS_MOVER_PROGS];
static uint32_t s_n_mover_prog, s_frame_draw, s_frame_no;
/* Mode 2: draws (program and count) whose vertices moved unlike the camera: sampled every frame. */
#define UPS_MOVER_K2 48
static uint64_t s_mover_k2[UPS_MOVER_K2];
static uint32_t s_mover_k2_age[UPS_MOVER_K2], s_n_mover_k2;
static uint64_t s_vs_draws, s_vs_objs;   /* for the log */
static int ups_mover_k2(uint64_t k2)
{
    for (uint32_t i = 0; i < s_n_mover_k2; i++) if (s_mover_k2[i] == k2) return (int)i;
    return -1;
}
static void ups_mover_k2_add(uint64_t k2)
{
    const int i = ups_mover_k2(k2);
    if (i >= 0) { s_mover_k2_age[i] = s_frame_no; return; }
    /* Full: the one not seen moving for longest goes. */
    uint32_t at = s_n_mover_k2 < UPS_MOVER_K2 ? s_n_mover_k2++ : 0;
    if (at == 0 && s_n_mover_k2 == UPS_MOVER_K2)
        for (uint32_t j = 1; j < UPS_MOVER_K2; j++) if (s_mover_k2_age[j] < s_mover_k2_age[at]) at = j;
    s_mover_k2[at] = k2; s_mover_k2_age[at] = s_frame_no;
}
static int ups_is_mover_prog(uint64_t prog)
{
    for (uint32_t i = 0; i < s_n_mover_prog; i++) if (s_mover_prog[i] == prog) return 1;
    return 0;
}
static int ups_wvp_want(const rsx_ups_draw* d)
{
    const uint32_t i = s_frame_draw++;
    if (i < 48u) return 1;
    if (!s_obj_mv) return i < 64u;   /* the camera needs no more */
    if (d->prog && ups_is_mover_prog(d->prog)) return 1;
    if (s_obj_mv >= 2 && d->key2 && ups_mover_k2(d->key2) >= 0) return 1;
    /* Two frames in a row, so the second can match the first. */
    return ((d->key2 >> 7) % 61u) == ((s_frame_no >> 1) % 61u);
}

static void ups_wvp_note(const rsx_ups_draw* d)
{
    ups_wvp* list = s_wvp[s_wcur];
    uint32_t* n = &s_nwvp[s_wcur];
    if (*n >= UPS_WVP_MAX || !d->eval_pos || !d->key) return;
    /* The same buffers drawn again (instances of one mesh: lamp posts, cars)
     * are told apart by their order in the frame -- matching the first
     * instance now with another one last frame looks like a large motion. */
    uint64_t key = d->key, occ = 0;
    for (uint32_t i = 0; i < *n; i++) if (list[i].base == d->key) occ++;
    if (occ) key ^= occ * 0x9E3779B97F4A7C15ull;
    s_wvp_seen++;
    static const float in[5][4] = { { 0, 0, 0, 1 }, { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 1, 1, 1, 1 } };
    float o[5][4];
    for (int k = 0; k < 5; k++) if (!d->eval_pos(in[k], o[k])) return;
    /* Linear in the position (no skinning, no morph): the fifth agrees. */
    double mag = 0.0;
    for (int r = 0; r < 4; r++) {
        const double want = (double)o[1][r] + o[2][r] + o[3][r] - 2.0 * o[0][r];
        const double err = fabs(want - o[4][r]);
        mag += fabs(o[4][r]);
        if (!(err <= 1e-3 * (fabs(want) + 1.0))) { s_wvp_nonlin++; return; }
    }
    if (!(mag > 0.0) || !isfinite(mag)) return;
    ups_wvp* w = &list[(*n)++];
    w->base = d->key;
    w->key = key;
    w->key2 = d->key2;
    w->prog = d->prog;
    w->ns = 0;
    w->vsamp = 0;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 3; c++) w->m.m[c * 4 + r] = (double)o[c + 1][r] - o[0][r];
        w->m.m[12 + r] = o[0][r];
    }
    /* Moved on its own? Its reprojection against last frame's camera; only
     * those get their vertices sampled (32 through the vertex program). */
    if (!s_obj_mv || !s_have_last_cam || !d->sample_clip) return;
    /* Mode 2: the vertices themselves: 32 every frame for a known mover, 12 for the rotating look at
     * the rest (each draw two frames in a row every 122). */
    if (s_obj_mv >= 2 && d->key2) {
        const int mover = ups_mover_k2(d->key2) >= 0;
        if (!mover && ((d->key2 >> 7) % 61u) != ((s_frame_no >> 1) % 61u)) return;
        w->ns = d->sample_clip(w->clip, mover ? 32u : 12u);
        w->vsamp = w->ns >= 3;
        s_vs_draws++;
        return;
    }
    const ups_wvp* p = ups_wvp_prev(w, s_wcur ^ 1u);
    if (!p) return;
    m4 inv;
    if (!m4_inv(&w->m, &inv)) return;
    const m4 r = m4_mul(&p->m, &inv);
    double a[10], b[10], cam[16];
    for (int i = 0; i < 16; i++) cam[i] = s_last_cam[i];
    if (!ups_probe(r.m, a) || !ups_probe(cam, b)) return;
    const double dd = ups_probe_diff(a, b);
    s_od_cmp++;
    static const double lim[4] = { 0.001, 0.004, 0.02, 0.1 };
    for (int k = 0; k < 4; k++) if (dd > lim[k]) s_od_over[k]++;
    if (dd > s_od_max && dd < 10.0) {
        s_od_max = dd; s_od_max_prog = d->prog;
        s_od_max_at[0] = o[0][3] > 1e-6f ? o[0][0] / o[0][3] : 9.f;
        s_od_max_at[1] = o[0][3] > 1e-6f ? o[0][1] / o[0][3] : 9.f;
    }
    /* Over 0.25 NDC (an eighth of the screen) in one frame: not one object's
     * motion but two different draws matched; left with the camera's. */
    if (dd > 0.004 && dd < 0.25) {
        w->ns = d->sample_clip(w->clip, 32);
        if (w->ns >= 3) s_od_sampled++; else s_od_nosample++;
    }
}

/* This frame's reprojection from the draws both frames share; 0 when fewer
 * than three agree to be compared. */
static int ups_wvp_reproj(float out[16], uint32_t* used)
{
    const uint32_t cur = s_wcur, prev = cur ^ 1u;
    static m4 cand[UPS_WVP_MAX];
    static double pts[UPS_WVP_MAX][10];
    static const double T[5][3] = { { -0.5, -0.5, 0.5 }, { 0.5, -0.5, 0.5 }, { 0.0, 0.0, 0.9 }, { -0.5, 0.5, 0.99 }, { 0.5, 0.5, 0.2 } };
    uint32_t n = 0;
    for (uint32_t i = 0; i < s_nwvp[cur]; i++)
        for (uint32_t once = 0; once < 1u; once++) {
            const ups_wvp* p = ups_wvp_prev(&s_wvp[cur][i], prev);
            if (!p) break;
            if (p->key == s_wvp[cur][i].key) s_wvp_by_key++; else s_wvp_by_key2++;
            m4 inv;
            if (!m4_inv(&s_wvp[cur][i].m, &inv)) break;
            cand[n] = m4_mul(&p->m, &inv);
            int ok = 1;
            for (int t = 0; t < 5 && ok; t++) {
                double p[4];
                for (int r = 0; r < 4; r++)
                    p[r] = cand[n].m[r] * T[t][0] + cand[n].m[4 + r] * T[t][1] + cand[n].m[8 + r] * T[t][2] + cand[n].m[12 + r];
                ok = p[3] > 1e-9 && isfinite(p[0]) && isfinite(p[1]);
                if (ok) { pts[n][t * 2] = p[0] / p[3]; pts[n][t * 2 + 1] = p[1] / p[3]; }
            }
            if (ok) n++;
            break;
        }
    *used = n;
    if (n < 3) return 0;
    uint32_t best = 0;
    double best_d = 1e300;
    for (uint32_t i = 0; i < n; i++) {
        double sum = 0.0;
        for (uint32_t j = 0; j < n; j++)
            for (int k = 0; k < 10; k++) sum += fabs(pts[i][k] - pts[j][k]);
        if (sum < best_d) { best_d = sum; best = i; }
    }
    for (int i = 0; i < 16; i++) out[i] = (float)cand[best].m[i];
    return 1;
}

/* Mode 2: a draw whose vertices were sampled this frame and last. Each vertex's position last frame
 * against where the camera alone puts it: when they disagree (0.002 NDC, a pixel or so) the object
 * moved on its own, and its region gets the 2D affine map (least squares over the vertices) from
 * where they are now to where they were. */
static void ups_vertex_object(const ups_wvp* w, const ups_wvp* p, const float cam[16], ups_frame* f)
{
    if (!p || !p->vsamp || p->ns != w->ns || f->n_obj >= UPS_MAX_OBJ) return;
    double cx[32], cy[32], cz[32], px[32], py[32], res = 0.0;
    uint32_t n = 0;
    for (uint32_t k = 0; k < w->ns; k++) {
        const float* c = w->clip[k], *q = p->clip[k];
        if (!(c[3] > 1e-6f) || !(q[3] > 1e-6f)) continue;
        const double x = c[0] / c[3], y = c[1] / c[3], z = c[2] / c[3];
        if (fabs(x) > 1.5 || fabs(y) > 1.5) continue;
        double e[4];
        for (int r = 0; r < 4; r++) e[r] = cam[r] * x + cam[4 + r] * y + cam[8 + r] * z + cam[12 + r];
        if (!(e[3] > 1e-9)) continue;
        cx[n] = x; cy[n] = y; cz[n] = z; px[n] = q[0] / q[3]; py[n] = q[1] / q[3];
        res += fabs(px[n] - e[0] / e[3]) + fabs(py[n] - e[1] / e[3]);
        n++;
    }
    if (n < 6) return;
    res /= 2.0 * n;
    if (getenv("PS3RECOMP_TU_DEBUG_VS") && (s_frame_no % 120u) == 0u) {
        double x0 = 9, x1 = -9, y0 = 9, y1 = -9;
        for (uint32_t k = 0; k < n; k++) { x0 = fmin(x0, cx[k]); x1 = fmax(x1, cx[k]); y0 = fmin(y0, cy[k]); y1 = fmax(y1, cy[k]); }
        fprintf(stderr, "[upscale] vs frame %u draw %016llx n %u res %.4f rect (%.2f %.2f)-(%.2f %.2f) same buffer %d\n", s_frame_no,
                (unsigned long long)w->key2, n, res, x0, y0, x1, y1, p->key == w->key);
    }
    /* Under 0.002: the camera explains it. Over 0.25: two different draws matched. */
    if (res < 0.002 || res > 0.25) return;
    /* Least squares prev = A * now + t, for x and y on their own (normal equations, 3x3). */
    double S[3][3] = { { 0 } }, bx[3] = { 0 }, by[3] = { 0 };
    for (uint32_t k = 0; k < n; k++) {
        const double v[3] = { cx[k], cy[k], 1.0 };
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j < 3; j++) S[i][j] += v[i] * v[j];
            bx[i] += v[i] * px[k]; by[i] += v[i] * py[k];
        }
    }
    /* A thin or point-like sample set leaves A unknown: the mean translation then. */
    const double det = S[0][0] * (S[1][1] * S[2][2] - S[1][2] * S[2][1]) - S[0][1] * (S[1][0] * S[2][2] - S[1][2] * S[2][0]) +
                       S[0][2] * (S[1][0] * S[2][1] - S[1][1] * S[2][0]);
    double ax[3] = { 1, 0, 0 }, ay[3] = { 0, 1, 0 };
    if (fabs(det) > 1e-9 * (double)n * n * n) {
        for (int c = 0; c < 3; c++) {   /* Cramer */
            double Mx[3][3], My[3][3];
            for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { Mx[i][j] = j == c ? bx[i] : S[i][j]; My[i][j] = j == c ? by[i] : S[i][j]; }
            ax[c] = (Mx[0][0] * (Mx[1][1] * Mx[2][2] - Mx[1][2] * Mx[2][1]) - Mx[0][1] * (Mx[1][0] * Mx[2][2] - Mx[1][2] * Mx[2][0]) +
                     Mx[0][2] * (Mx[1][0] * Mx[2][1] - Mx[1][1] * Mx[2][0])) / det;
            ay[c] = (My[0][0] * (My[1][1] * My[2][2] - My[1][2] * My[2][1]) - My[0][1] * (My[1][0] * My[2][2] - My[1][2] * My[2][0]) +
                     My[0][2] * (My[1][0] * My[2][1] - My[1][1] * My[2][0])) / det;
        }
    } else {
        double tx = 0, ty = 0;
        for (uint32_t k = 0; k < n; k++) { tx += px[k] - cx[k]; ty += py[k] - cy[k]; }
        ax[2] = tx / n; ay[2] = ty / n;
    }
    if (!isfinite(ax[0] + ax[1] + ax[2] + ay[0] + ay[1] + ay[2])) return;
    ups_mover_k2_add(w->key2);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
    for (uint32_t k = 0; k < n; k++) {
        x0 = fminf(x0, (float)cx[k]); x1 = fmaxf(x1, (float)cx[k]);
        y0 = fminf(y0, (float)cy[k]); y1 = fmaxf(y1, (float)cy[k]);
        z0 = fminf(z0, (float)cz[k]); z1 = fmaxf(z1, (float)cz[k]);
    }
    const float mx = 0.1f * (x1 - x0) + 0.01f, my = 0.1f * (y1 - y0) + 0.01f, mz = 0.1f * (z1 - z0) + 0.0005f;
    const uint32_t o = f->n_obj++;
    f->obj[o].rect[0] = x0 - mx; f->obj[o].rect[1] = y0 - my; f->obj[o].rect[2] = x1 + mx; f->obj[o].rect[3] = y1 + my;
    f->obj[o].z[0] = z0 - mz; f->obj[o].z[1] = z1 + mz;
    /* guest NDC (x, y, z, 1) -> previous clip, w = 1; z as now (the shader uses x and y). */
    float* m = f->obj[o].m;
    memset(m, 0, 64);
    m[0] = (float)ax[0]; m[4] = (float)ax[1]; m[12] = (float)ax[2];
    m[1] = (float)ay[0]; m[5] = (float)ay[1]; m[13] = (float)ay[2];
    m[10] = 1.0f; m[15] = 1.0f;
    s_vs_objs++;
}

/* The objects that moved unlike the camera this frame, nearest first. */
static void ups_wvp_objects(const float cam[16], ups_frame* f)
{
    const uint32_t cur = s_wcur, prev = cur ^ 1u;
    double pc[10], camd[16];
    for (int i = 0; i < 16; i++) camd[i] = cam[i];
    if (!ups_probe(camd, pc)) return;
    f->n_obj = 0;
    for (uint32_t i = 0; i < s_nwvp[cur] && f->n_obj < UPS_MAX_OBJ; i++) {
        const ups_wvp* w = &s_wvp[cur][i];
        if (w->ns < 3) continue;
        if (w->vsamp) {
            /* Not instances of one mesh (lamp posts, trees): told apart only by their order in the
             * frame, which the vertices show is not stable -- matched wrong they look like motion. */
            uint32_t same = 0;
            for (uint32_t j = 0; j < s_nwvp[cur] && same < 2u; j++) same += s_wvp[cur][j].base == w->base;
            if (same < 2u) ups_vertex_object(w, ups_wvp_prev(w, prev), cam, f);
            continue;
        }
        for (uint32_t once = 0; once < 1u; once++) {
            const ups_wvp* p = ups_wvp_prev(w, prev);
            if (!p) break;
            m4 inv;
            if (!m4_inv(&w->m, &inv)) break;
            const m4 r = m4_mul(&p->m, &inv);
            double pr[10];
            if (!ups_probe(r.m, pr)) break;
            const double od = ups_probe_diff(pr, pc);
            if (od <= 0.004 || od >= 0.25) break;
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
            for (uint32_t k = 0; k < w->ns; k++) {
                const float* c = w->clip[k];
                if (!(c[3] > 1e-6f)) continue;
                const float x = c[0] / c[3], y = c[1] / c[3], z = c[2] / c[3];
                x0 = fminf(x0, x); x1 = fmaxf(x1, x); y0 = fminf(y0, y); y1 = fmaxf(y1, y); z0 = fminf(z0, z); z1 = fmaxf(z1, z);
            }
            if (x1 < x0 || x1 < -1.2f || x0 > 1.2f || y1 < -1.2f || y0 > 1.2f) break;
            /* 32 vertices miss the extremes: 10% of the size around, and some depth. */
            const float mx = 0.1f * (x1 - x0) + 0.01f, my = 0.1f * (y1 - y0) + 0.01f, mz = 0.1f * (z1 - z0) + 0.0005f;
            if (w->prog && !ups_is_mover_prog(w->prog))
                s_mover_prog[s_n_mover_prog++ % UPS_MOVER_PROGS] = w->prog;
            if (s_n_mover_prog > UPS_MOVER_PROGS) s_n_mover_prog = UPS_MOVER_PROGS;
            const uint32_t o = f->n_obj++;
            f->obj[o].rect[0] = x0 - mx; f->obj[o].rect[1] = y0 - my; f->obj[o].rect[2] = x1 + mx; f->obj[o].rect[3] = y1 + my;
            f->obj[o].z[0] = z0 - mz; f->obj[o].z[1] = z1 + mz;
            for (int q = 0; q < 16; q++) f->obj[o].m[q] = (float)r.m[q];
            break;
        }
    }
    /* Nearest first: the shader takes the first region that holds a pixel. */
    for (uint32_t a = 1; a < f->n_obj; a++)
        for (uint32_t b = a; b > 0 && f->obj[b].z[0] < f->obj[b - 1].z[0]; b--) {
            __typeof__(f->obj[0]) t = f->obj[b]; f->obj[b] = f->obj[b - 1]; f->obj[b - 1] = t;
        }
}

/* ---- the drain side: jitter and the scene of each frame -------------------- */
#define UPS_CAND 8
static struct {
    uint32_t frame;
    /* This frame's jitter: render pixels, and as NDC for the draws. */
    float jx, jy, jndc_x, jndc_y;
    uint32_t jit_zeta;             /* the depth buffer the jitter goes to: last frame's scene */
    uint32_t scene_w, scene_h;     /* the display buffer's guest size */
    /* Candidates for this frame's scene depth: draws that test or write it at the scene's size. */
    uint32_t cand[UPS_CAND], cand_n[UPS_CAND];
    float    cand_xf[UPS_CAND][8];
    uint32_t jittered;             /* draws given the jitter this frame */
    uint64_t jit_skip_mrt, jit_skip_pass, jit_testonly, jit_display;   /* for the log: left out (MRT4, screen pass), test-only jittered */
    uint32_t draws;                /* every draw this frame */
    uint64_t wvp_used;             /* draws matched across frames for the camera, for the log */
    uint64_t obj_n;                /* moving objects given their own motion, for the log */
    uint32_t scene_draws;          /* draws that went to a candidate scene depth */
    int      snap_asked;           /* the HUD's snapshot was asked for this frame */
    uint32_t snap_surface, snap_tex;
    int      zkeep_asked;          /* the scene's depth was kept at its clear this frame */
    uint32_t zkeep_tex;
    uint32_t log_zkept;            /* frames with it, for the log */
    uint32_t presented[2];         /* the last two presented surfaces: the display buffers in use */
    int      have_prev;
    m4       prev_world_to_clip;
    double   prev_eye[3];
    uint32_t prev_zeta;
    uint32_t log_frames;
    uint64_t log_jit;
} D;

static void ups_next_jitter(void)
{
    const uint32_t rw = __atomic_load_n(&s_render_w, __ATOMIC_RELAXED);
    const uint32_t rh = __atomic_load_n(&s_render_h, __ATOMIC_RELAXED);
    D.jx = D.jy = D.jndc_x = D.jndc_y = 0.0f;
    if (!g_ups_cfg.jitter || !rw || !rh) return;
    /* The phase count for the scale the upscaler really does, the larger of the two axes: with
     * the picture stretched to the window (ultrawide picture on a 16:10 monitor, say) the rows
     * grow more than the preset's ratio, and too few phases leave those rows under-sampled. */
    const uint32_t ow = __atomic_load_n(&s_out_w, __ATOMIC_RELAXED), oh = __atomic_load_n(&s_out_h, __ATOMIC_RELAXED);
    float ratio = g_ups_cfg.ratio;
    if (ow && oh) ratio = fmaxf((float)ow / (float)rw, (float)oh / (float)rh);
    const uint32_t phases = ups_jitter_phases(ratio > 1.0f ? (ratio < 4.0f ? ratio : 4.0f) : 1.0f);
    const uint32_t i = D.frame % phases + 1u;
    D.jx = ups_halton(i, 2u) - 0.5f;
    D.jy = ups_halton(i, 3u) - 0.5f;
    /* Host NDC runs down with the image rows (Vulkan), so a +y pixel is +y NDC. */
    D.jndc_x = 2.0f * D.jx / (float)rw;
    D.jndc_y = 2.0f * D.jy / (float)rh;
}

/* The HUD: the first flat draw into the display buffer, after the scene,
 * that reads no render target (the composite and the post passes do). The
 * buffer as it stands then is the picture without the HUD; the Vulkan side
 * upscales that and lays the HUD back over it (upscale_hud.comp), so the
 * upscaler's history never holds the HUD. */
static int ups_is_presented(uint32_t color)
{
    return color && (color == D.presented[0] || color == D.presented[1]);
}

static uint32_t ups_hud_start(const rsx_ups_draw* d)
{
    /* PS3RECOMP_TU_LOG: the display buffer's draws of one 3D frame, to see
     * what the HUD's first draw looks like. */
    static int said_frames;
    const int disp = d->display_target || ups_is_presented(d->color);
    if (g_ups_cfg.log && disp && D.scene_draws >= 16u && said_frames < 2 && D.frame > 2000u) {
        static uint32_t last_frame, n;
        if (last_frame != D.frame) { if (n) said_frames++; last_frame = D.frame; n = 0; }
        if (said_frames < 2 && n++ < 160)
            fprintf(stderr, "[upscale] frame %u display draw %u: registered %u targets %u zeta %u test %u write %u "
                    "samples-target %u verts %u clip %ux%u\n", D.frame, n, d->display_target, d->n_targets, d->zeta,
                    d->depth_test, d->depth_write, d->samples_target, d->n_draw, d->clip_w, d->clip_h);
    }
    /* The picture before the HUD is not to be had from one snapshot.
     * Measured (one world frame, 125 draws into the display buffer): 26 flat
     * depth-writing draws (the power meter) come first, over an intermediate
     * picture (green-dominant), then the full-screen composite passes, the
     * transparent 3D, the minimap's 81 tiles, and a last full-screen pass --
     * the meter is in the buffer before the final picture is. A snapshot at
     * the first flat draw held the intermediate (the whole frame then read
     * as "HUD" and the upscaler's result was thrown away), one after the
     * last render-target read held the HUD. Off unless asked for
     * (PS3RECOMP_TU_HUD_SNAPSHOT=1, the rule below); by default the HUD goes
     * through the upscaler and the motion pass gives it zero motion
     * (upscale_mv.comp: what the game's HUD wrote to the cleared depth). */
    static int want = -1;
    if (want < 0) { const char* e = getenv("PS3RECOMP_TU_HUD_SNAPSHOT"); want = e && e[0] == '1'; }
    if (!want || d->depth_test) return 0;
    if (D.snap_asked || D.scene_draws < 16u || !disp || d->n_targets != 1) return 0;
    D.snap_asked = 1;
    D.snap_surface = d->color;
    return RSX_UPS_SNAPSHOT;
}

static uint64_t s_snaps;   /* snapshots asked, for the log */
static void ups_snapshot(uint32_t tex)
{
    D.snap_tex = tex;
    s_snaps++;
}

/* The game clears the scene's depth before the HUD (measured: at the present
 * only the HUD's own depth is left in it), so the motion pass would see the
 * far plane everywhere. The clear of the depth buffer that most of this
 * frame's 3D draws went to, once there have been enough of them, keeps a
 * copy (rsx_upscale_hooks.h depth_clear). */
static uint32_t ups_depth_clear(uint32_t depth)
{
    if (!s_zkeep || D.zkeep_asked || !depth) return 0;
    uint32_t best = UPS_CAND;
    for (uint32_t i = 0; i < UPS_CAND; i++)
        if (D.cand_n[i] && (best == UPS_CAND || D.cand_n[i] > D.cand_n[best])) best = i;
    if (best == UPS_CAND || D.cand[best] != depth || D.cand_n[best] < 16u) return 0;
    D.zkeep_asked = 1;
    return 1;
}
static void ups_depth_kept(uint32_t tex)
{
    D.zkeep_tex = tex;
}

static uint32_t ups_draw(const rsx_ups_draw* d, float xf[8])
{
    D.draws++;
    const uint32_t hud = ups_hud_start(d);
    if (hud) return hud;
    /* The display buffer, once this frame's scene is drawn: the composite passes, then the
     * transparent 3D, the HUD and the minimap (measured, "O HUD" in docs/UPSCALERS.md). It is
     * the picture the upscaler takes, told it is jittered: a draw here that does not read a
     * render target (all but the composite passes, which read the jittered scene at their own
     * pixels) gets the jitter too, or FSR 4 shakes it by the jitter (the HUD's text, the arcs).
     * PS3RECOMP_TU_HUD_JITTER=0 leaves them as drawn (A/B). */
    if ((d->display_target || ups_is_presented(d->color)) && D.scene_draws >= 16u) {
        static int hud_jit = -1;
        if (hud_jit < 0) { const char* e = getenv("PS3RECOMP_TU_HUD_JITTER"); hud_jit = !(e && e[0] == '0'); }
        if (hud_jit && !d->samples_target && d->clip_w == D.scene_w && d->clip_h == D.scene_h &&
            (D.jndc_x != 0.0f || D.jndc_y != 0.0f)) {
            xf[4] += D.jndc_x;
            xf[5] += D.jndc_y;
            D.jit_display++;
        }
        return 0;
    }
    if (!D.scene_w || !d->zeta || d->clip_w != D.scene_w || d->clip_h != D.scene_h) return 0;
    if (!d->depth_test && !d->depth_write) return 0;
    if (ups_is_presented(d->color) || d->display_target) return 0;
    /* Candidates: the first transform seen with each depth buffer. */
    uint32_t i = 0;
    while (i < UPS_CAND && D.cand_n[i] && D.cand[i] != d->zeta) i++;
    if (i < UPS_CAND) {
        if (!D.cand_n[i]) { D.cand[i] = d->zeta; memcpy(D.cand_xf[i], xf, sizeof D.cand_xf[i]); }
        D.cand_n[i]++;
    }
    D.scene_draws++;
    if (s_cam_src_wvp && d->depth_write && (!D.jit_zeta || d->zeta == D.jit_zeta) && ups_wvp_want(d))
        ups_wvp_note(d);
    /* Which of the scene's draws get the jitter (PS3RECOMP_TU_JITTER_RULE, A/B):
     *   2 (default) the geometry: everything except draws into four or more render targets (the
     *     characters' skin in the cutscenes) and draws that test depth without writing it AND read a
     *     render target (screen-space passes drawn over the scene: they read the jittered targets
     *     at their own pixels, so their output is jittered already -- with the shift on them too the
     *     faces came out in big black patches, ps3infamou #3);
     *   1 also leaves out every draw that tests depth without writing it (the rule of #3): glass,
     *     glows, decals, Cole's arcs and the transparencies then reach the upscaler unjittered while
     *     it is told they are -- FSR 4 turns that into the shake of the picture (docs/UPSCALERS.md
     *     "Tremor"), FSR 2/3 into a softer shimmer;
     *   0 every draw into the scene's depth. */
    static int jit_rule = -1;
    if (jit_rule < 0) {
        const char* e = getenv("PS3RECOMP_TU_JITTER_RULE");
        jit_rule = e && *e >= '0' && *e <= '2' ? *e - '0' : 2;
    }
    /* PS3RECOMP_TU_DEBUG_SHIFT=mrt|pass: those draws moved 20 px right, to see on screen what they are. */
    static int dbg_shift = -1;
    if (dbg_shift < 0) {
        const char* e = getenv("PS3RECOMP_TU_DEBUG_SHIFT");
        dbg_shift = !e ? 0 : !strcmp(e, "mrt") ? 1 : !strcmp(e, "pass") ? 2 : 0;
    }
    if (dbg_shift && (dbg_shift == 1 ? d->n_targets >= 4 : (!d->depth_write && d->n_targets < 4)))
        xf[4] += 40.0f / (float)(D.scene_w ? D.scene_w : 1280u);
    if (jit_rule && d->n_targets >= 4) { D.jit_skip_mrt++; return 0; }
    if (jit_rule && !d->depth_write) {
        if (jit_rule == 1 || d->samples_target) { D.jit_skip_pass++; return 0; }
        D.jit_testonly++;
    }
    /* Not the HUD's own 3D bits (the minimap, the meters): they test the
     * scene's depth but draw into the display buffer, where nothing is 3D. */
    if (d->zeta == D.jit_zeta && (D.jndc_x != 0.0f || D.jndc_y != 0.0f) && !ups_is_presented(d->color) &&
        !d->display_target) {
        xf[4] += D.jndc_x;
        xf[5] += D.jndc_y;
        D.jittered++;
    }
    return 0;
}

static void ups_present(uint32_t surface, uint32_t w, uint32_t h)
{
    ups_frame f;
    memset(&f, 0, sizeof f);
    /* A present with nothing drawn since the last shows the same image: the
     * Vulkan side shows its last result again, and nothing moves on. */
    if (!D.draws && D.frame) {
        f.repeat = 1;
        ups_frame_push(&f);
        return;
    }
    f.seq = D.frame;
    f.jx = D.jx; f.jy = D.jy;
    f.split = cellGcm_flip_split_view() >= 0;
    /* The scene: the depth buffer most of this frame's 3D draws went to. */
    uint32_t best = UPS_CAND;
    for (uint32_t i = 0; i < UPS_CAND; i++)
        if (D.cand_n[i] && (best == UPS_CAND || D.cand_n[i] > D.cand_n[best])) best = i;
    if (best < UPS_CAND && D.cand_n[best] >= 16u) {
        f.scene = 1;
        f.zeta = D.cand[best];
        f.zgw = D.scene_w; f.zgh = D.scene_h;
        memcpy(f.xf, D.cand_xf[best], sizeof f.xf);
        /* The jitter only went to it if it was last frame's scene too. */
        if (D.cand[best] != D.jit_zeta) f.jx = f.jy = 0.0f;
        if (D.snap_asked && D.snap_tex && D.snap_surface == surface) f.hud_snap = D.snap_tex;
        if (D.zkeep_asked && D.zkeep_tex && s_zkeep) { f.zkept = D.zkeep_tex; D.log_zkept++; }
    }
    ups_cam cam;
    if (f.scene && ups_cam_for_frame(&cam)) {
        const m4 prev = D.have_prev ? D.prev_world_to_clip : cam.world_to_clip;
        if (ups_reproj(&cam.world_to_clip, &prev, f.reproj)) {
            f.z_a = (float)cam.z_a; f.z_b = (float)cam.z_b; f.z_s = (float)cam.z_s;
            /* Near and far as the depth buffer's 0 and 1 map them. */
            const double z[3] = { cam.z_a, cam.z_b, cam.z_s };
            f.near_z = (float)ups_view_depth(z, 0.0, f.xf[2], f.xf[6]);
            f.far_z = (float)ups_view_depth(z, 1.0, f.xf[2], f.xf[6]);
            f.fov_y = (float)(2.0 * atan(cam.tan_y > 0.0f ? cam.tan_y : 0.7));
            f.has_cam = isfinite(f.near_z) && isfinite(f.far_z) && f.near_z != f.far_z;
            /* A cut: the eye jumped -- more than 3 m (the world is in cm) in a
             * frame is no run, no glide; the history would only ghost. */
            if (D.have_prev) {
                const double dx = cam.eye[0] - D.prev_eye[0], dy = cam.eye[1] - D.prev_eye[1], dz = cam.eye[2] - D.prev_eye[2];
                if (dx * dx + dy * dy + dz * dz > 300.0 * 300.0) f.reset = 1;
            }
            if (g_ups_cfg.log) {   /* which frames' cameras moved, 100 at a time */
                static char moved[101]; static uint32_t nm;
                moved[nm++] = memcmp(&D.prev_world_to_clip, &cam.world_to_clip, sizeof cam.world_to_clip) ? '1' : '.';
                if (nm == 100u) { moved[100] = 0; fprintf(stderr, "[upscale] camera moved: %s\n", moved); nm = 0; }
            }
            D.prev_world_to_clip = cam.world_to_clip;
            for (int i = 0; i < 3; i++) D.prev_eye[i] = cam.eye[i];
            if (!D.have_prev) f.reset = 1;
            D.have_prev = 1;
        }
    } else {
        D.have_prev = 0;
    }
    if (s_cam_src_wvp && f.scene) {
        uint32_t used = 0;
        float re[16];
        if (ups_wvp_reproj(re, &used)) {
            memcpy(f.reproj, re, sizeof re);
            ups_wvp_objects(re, &f);
            memcpy(s_last_cam, re, sizeof re);
            s_have_last_cam = 1;
            D.obj_n += f.n_obj;
            if (!f.has_cam) {   /* depth conversion still needs the CView's projection */
                f.reset = 1;
            }
        } else if (s_cam_src_wvp == 2) {
            f.has_cam = 0;
        }
        D.wvp_used += used;
    }
    s_wcur ^= 1u;
    s_nwvp[s_wcur] = 0;
    s_frame_draw = 0;
    s_frame_no++;
    if (f.scene && f.zeta != D.prev_zeta) f.reset = 1;
    D.prev_zeta = f.scene ? f.zeta : 0u;
    ups_frame_push(&f);

    if (g_ups_cfg.log && f.scene && (D.frame % 120u) == 0u) {
        ups_cam c2;
        if (ups_cam_for_frame(&c2))
            fprintf(stderr, "[upscale] camera at frame %u: view 0x%08X eye (%.2f, %.2f, %.2f) rows (%.3f %.3f %.3f) "
                    "(%.3f %.3f %.3f) (%.3f %.3f %.3f), reproj t (%.4f, %.4f, %.4f)\n", D.frame, c2.view,
                    c2.eye[0], c2.eye[1], c2.eye[2], c2.axis[0][0], c2.axis[0][1], c2.axis[0][2],
                    c2.axis[1][0], c2.axis[1][1], c2.axis[1][2], c2.axis[2][0], c2.axis[2][1], c2.axis[2][2],
                    f.reproj[12], f.reproj[13], f.reproj[14]);
        else
            fprintf(stderr, "[upscale] camera at frame %u: no snapshot\n", D.frame);
    }
    if (g_ups_cfg.log) {
        D.log_jit += D.jittered;
        if (++D.log_frames == 600u) {
            fprintf(stderr, "[upscale] 600 frames: scene depth %u (%u draws at %ux%u), %.0f jittered draws a frame, "
                    "camera %s (%.1f draws matched, %.1f moving objects a frame), jitter (%.3f, %.3f), near %.3f far %.1f\n",
                    f.zeta, best < UPS_CAND ? D.cand_n[best] : 0u, D.scene_w, D.scene_h,
                    (double)D.log_jit / 600.0, f.has_cam ? "yes" : "no", (double)D.wvp_used / 600.0, (double)D.obj_n / 600.0,
                    f.jx, f.jy, f.near_z, f.far_z);
            fprintf(stderr, "[upscale] per frame: %.1f depth-writing draws looked at, %.1f not linear in the position "
                    "(skinned on the GPU), matched by buffer %.1f, by program and count %.1f\n",
                    s_wvp_seen / 600.0, s_wvp_nonlin / 600.0, s_wvp_by_key / 600.0, s_wvp_by_key2 / 600.0);
            fprintf(stderr, "[upscale] scene depth kept at its clear in %u of 600 frames; HUD snapshots %.2f a frame; "
                    "frame records dropped unread %u (total)\n", D.log_zkept, s_snaps / 600.0, s_ring_drops);
            fprintf(stderr, "[upscale] jitter per frame: left out %.1f MRT4 draws, %.1f depth-test-only passes that read "
                    "a target; given to %.1f depth-test-only draws (transparencies) and %.1f display-buffer draws\n",
                    D.jit_skip_mrt / 600.0, D.jit_skip_pass / 600.0, D.jit_testonly / 600.0, D.jit_display / 600.0);
            D.jit_skip_mrt = D.jit_skip_pass = D.jit_testonly = D.jit_display = 0;
            s_snaps = 0;
            D.log_zkept = 0;
            if (s_obj_mv)
                fprintf(stderr, "[upscale] own motion per frame: %.1f compared, over 0.001/0.004/0.02/0.1 NDC %.1f/%.1f/%.1f/%.1f, "
                        "sampled %.1f, no vertices %.1f; largest %.4f (program %016llx, origin at %.2f, %.2f)\n",
                        s_od_cmp / 600.0, s_od_over[0] / 600.0, s_od_over[1] / 600.0, s_od_over[2] / 600.0, s_od_over[3] / 600.0,
                        s_od_sampled / 600.0, s_od_nosample / 600.0, s_od_max, (unsigned long long)s_od_max_prog,
                        s_od_max_at[0], s_od_max_at[1]);
            if (s_obj_mv >= 2)
                fprintf(stderr, "[upscale] vertex motion per frame: %.1f draws sampled, %.2f objects moving on their own, "
                        "%u draws known to move\n", s_vs_draws / 600.0, s_vs_objs / 600.0, s_n_mover_k2);
            s_vs_draws = s_vs_objs = 0;
            s_od_cmp = s_od_sampled = s_od_nosample = 0; s_od_max = 0.0;
            memset(s_od_over, 0, sizeof s_od_over);
            s_wvp_seen = s_wvp_nonlin = s_wvp_by_key = s_wvp_by_key2 = 0;
            D.log_frames = 0; D.log_jit = 0; D.wvp_used = 0; D.obj_n = 0;
        }
    }

    /* The next frame. */
    if (surface != D.presented[0]) { D.presented[1] = D.presented[0]; D.presented[0] = surface; }
    D.scene_w = w; D.scene_h = h;
    D.jit_zeta = f.scene ? f.zeta : 0u;
    memset(D.cand_n, 0, sizeof D.cand_n);
    D.jittered = 0;
    D.draws = 0;
    D.scene_draws = 0;
    D.snap_asked = 0;
    D.snap_tex = 0;
    D.zkeep_asked = 0;
    D.zkeep_tex = 0;
    D.frame++;
    ups_next_jitter();
    if (f.split) D.jndc_x = D.jndc_y = 0.0f;
}

/* ---- the table and the switch ------------------------------------------------ */
static const rsx_upscale_hooks k_hooks = {
    .guest_flip = ups_guest_flip,
    .drain_flip = ups_drain_flip,
    .draw = ups_draw,
    .snapshot = ups_snapshot,
    .present = ups_present,
    .vk_instance_setup = ups_vk_instance_setup,
    .vk_device_setup = ups_vk_device_setup,
    .vk_frame = ups_vk_frame,
    .vk_scale = ups_vk_scale,
    .vk_shutdown = ups_vk_shutdown,
    .depth_clear = ups_depth_clear,
    .depth_kept = ups_depth_kept,
};

static const char* const k_method_names[UPS_N_METHODS] = { "none", "fsr2", "fsr3", "fsr4", "dlss", "xess" };
static const struct { const char* name; float ratio; } k_quality[] = {
    { "native", 1.0f }, { "quality", 1.5f }, { "balanced", 1.7f },
    { "performance", 2.0f }, { "ultra_performance", 3.0f },
};

static float env_float(const char* name, float def, float lo, float hi)
{
    const char* e = getenv(name);
    if (!e || !*e) return def;
    char* end;
    const double v = strtod(e, &end);
    if (end == e || !isfinite(v)) return def;
    return v < lo ? lo : v > hi ? hi : (float)v;
}

/* The render size for the quality preset: the screen-family targets'
 * per-axis scale (rsx_res_axis.h), unless the environment already says. The
 * window rect is the monitor's height in full screen, else the scale's. */
static void ups_apply_quality(const char* q)
{
    if (!q || !*q || !strcmp(q, "custom")) return;
    if (getenv("PS3RECOMP_RES_SCALE_Y") || getenv("PS3RECOMP_RES_SCALE_X")) {
        fprintf(stderr, "[upscale] quality %s: PS3RECOMP_RES_SCALE_X/_Y already set, left as they are\n", q);
        return;
    }
    const char* oh = getenv("PS3RECOMP_TU_OUTPUT_H");   /* set by the export: the window's height */
    const long out_h = oh ? strtol(oh, NULL, 10) : 0;
    if (out_h < 360 || out_h > 8640) return;
    const double y = (double)out_h / (double)g_ups_cfg.ratio / 720.0;
    char b[32];
    /* A multiple of 1/1280 is what rsx_res_axis keeps exactly. */
    snprintf(b, sizeof b, "%.6f", floor(y * 1280.0 + 0.5) / 1280.0);
#ifdef _WIN32
    if (!getenv("PS3RECOMP_RES_SCALE_Y")) _putenv_s("PS3RECOMP_RES_SCALE_Y", b);
#else
    setenv("PS3RECOMP_RES_SCALE_Y", b, 0);
#endif
    fprintf(stderr, "[upscale] quality %s (%.2fx): picture drawn at %.0f rows for a %ld-row window (RES_SCALE_Y %s)\n",
            q, g_ups_cfg.ratio, y * 720.0, out_h, b);
}

void upscale_mod_init(void)
{
    const char* on = getenv("PS3RECOMP_MOD_UPSCALE");
    if (!on || on[0] != '1') return;
    ups_config* c = &g_ups_cfg;
    memset(c, 0, sizeof *c);
    c->method = UPS_FSR2;
    const char* m = getenv("PS3RECOMP_TU");
    if (m && *m) {
        c->method = -1;
        for (int i = 0; i < UPS_N_METHODS; i++) if (!strcmp(m, k_method_names[i])) c->method = i;
        if (c->method < 0) { fprintf(stderr, "[upscale] PS3RECOMP_TU=%s unknown: fsr2\n", m); c->method = UPS_FSR2; }
    }
    const char* e = getenv("PS3RECOMP_VK_MV_DEBUG");
    c->debug = e ? atoi(e) : 0;
    if (c->debug < 0 || c->debug >= UPS_DBG_N) c->debug = 0;
    e = getenv("PS3RECOMP_TU_JITTER");
    c->jitter = !(e && e[0] == '0');
    c->jitter_sign = env_float("PS3RECOMP_TU_JITTER_SIGN", 1.0f, -1.0f, 1.0f) < 0.0f ? -1.0f : 1.0f;
    e = getenv("PS3RECOMP_TU_CAM_LAG");
    c->cam_lag = e ? atoi(e) : 0;
    if (c->cam_lag < 0 || c->cam_lag > 2) c->cam_lag = 0;
    c->sharpness = env_float("PS3RECOMP_TU_SHARPNESS", 0.5f, 0.0f, 1.0f);
    e = getenv("PS3RECOMP_TU_LOG");
    c->log = e && e[0] && e[0] != '0';
    ups_view_axes(getenv("PS3RECOMP_TU_VIEW_AXES"));
    e = getenv("PS3RECOMP_TU_CAM_AT");
    s_cam_at_flip = !(e && !strcmp(e, "setfov"));
    e = getenv("PS3RECOMP_TU_CAM_SRC");   /* wvp (default), cview, wvp_only */
    s_cam_src_wvp = !(e && !strcmp(e, "cview")) + (e && !strcmp(e, "wvp_only"));
    e = getenv("PS3RECOMP_TU_OBJECT_MV");
    s_obj_mv = e && e[0] >= '1' && e[0] <= '2' ? e[0] - '0' : 0;
    e = getenv("PS3RECOMP_TU_ZKEEP");
    s_zkeep = !(e && e[0] == '0');
    e = getenv("PS3RECOMP_TU_CAM_TICKS");
    s_cam_ticks = e ? atoi(e) : 0;
    if (s_cam_ticks < 0 || s_cam_ticks > 3) s_cam_ticks = 0;
    if (!s_cam_at_flip) g_port_view_prepared = ups_view_prepared;
    const char* q = getenv("PS3RECOMP_TU_QUALITY");
    c->ratio = 1.5f;
    if (q && *q) {
        int found = 0;
        for (size_t i = 0; i < sizeof k_quality / sizeof k_quality[0]; i++)
            if (!strcmp(q, k_quality[i].name)) { c->ratio = k_quality[i].ratio; found = 1; }
        if (!found && strcmp(q, "custom")) {
            const float r = env_float("PS3RECOMP_TU_QUALITY", 0.0f, 1.0f, 4.0f);
            if (r >= 1.0f) c->ratio = r; else fprintf(stderr, "[upscale] PS3RECOMP_TU_QUALITY=%s unknown: quality\n", q);
        }
    }
    ups_apply_quality(q ? q : "quality");
    rsx_upscale_install(&k_hooks);
    fprintf(stderr, "[upscale] mod on: %s, jitter %s, sharpness %.2f, debug view %d, camera lag %d, view axes %s%d,%s%d,%s%d\n",
            k_method_names[c->method], c->jitter ? "on" : "off", c->sharpness, c->debug, c->cam_lag,
            s_axes_sign[0] < 0 ? "-" : "", s_axes_src[0], s_axes_sign[1] < 0 ? "-" : "", s_axes_src[1],
            s_axes_sign[2] < 0 ? "-" : "", s_axes_src[2]);
}
