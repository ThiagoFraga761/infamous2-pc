/* coop_net_test.c - build with -DCOOP_NET_TEST (see run_coop_net_test.sh). */
#include "../coop_net.h"
#include "../coop_follow.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>   /* socklen_t */
#  include <windows.h>
#else
#  include <arpa/inet.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("  FAIL %s:%d: %s -- ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t rng = 12345u;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }

static coop_state mk(float x, float vx) {
    coop_state s; memset(&s, 0, sizeof s);
    s.x = x; s.vx = vx; s.y = 1.5f; s.z = -2.25f; s.heading = 0.5f;
    s.hero_id = 7;
    return s;
}
static void inject(coop_net_t* n, uint32_t seq, uint32_t ts, const coop_state* s, uint32_t arr) {
    uint8_t p[COOP_NET_PKT_SIZE]; coop_net_hdr h; memset(&h, 0, sizeof h);
    h.seq = seq; h.ts_ms = ts;
    if (coop_net_pkt_encode(p, &h, s) != 0) { g_fail++; printf("  FAIL encode\n"); return; }
    coop_net_test_inject(n, p, sizeof p, arr);
}

static void test_serialization(void) {
    uint8_t p[COOP_NET_PKT_SIZE], q[COOP_NET_PKT_SIZE];
    coop_net_hdr h = { 3, 17, 0xFFFFFFF0u, 123456u, 99u }, h2;
    coop_state s, s2;
    printf("serialization\n");
    s.x = 1.0f; s.y = -2.5f; s.z = 1e6f; s.vx = 0.125f; s.vy = -7.0f; s.vz = 3.0f; s.heading = -3.14f;
    s.stick_x = -128; s.stick_y = 127; s.buttons = 0xA5C3; s.anim_clip = 0x1234; s.anim_time_ms = 999;
    s.flags = COOP_FLAG_AIRBORNE | COOP_FLAG_CUTSCENE; s.hero_id = 0xDEADBEEFu;
    s.rstick_x = -127; s.rstick_y = 64; s.cam_yaw = 0.0f; s.input_seq = 0xBEEF;
    h.kind = COOP_NET_K_ECHO;
    CHECK(coop_net_pkt_encode(p, &h, &s) == 0, "encode");
    CHECK(p[0] == 'C' && p[1] == 'N' && p[2] == 'E' && p[3] == 'T', "magic bytes");
    CHECK(p[8] == 0xF0 && p[11] == 0xFF, "seq little-endian");
    CHECK(coop_net_pkt_decode(p, sizeof p, &h2, &s2) == 0, "decode");
    CHECK(memcmp(&h, &h2, sizeof h) == 0 || (h.kind == h2.kind && h.seq == h2.seq && h.ts_ms == h2.ts_ms &&
          h.echo_ts_ms == h2.echo_ts_ms && h.echo_delay_ms == h2.echo_delay_ms), "header round trip");
    CHECK(s2.x == s.x && s2.y == s.y && s2.z == s.z && s2.vx == s.vx && s2.vy == s.vy && s2.vz == s.vz &&
          s2.heading == s.heading && s2.stick_x == s.stick_x && s2.stick_y == s.stick_y && s2.buttons == s.buttons &&
          s2.anim_clip == s.anim_clip && s2.anim_time_ms == s.anim_time_ms && s2.flags == s.flags &&
          s2.hero_id == s.hero_id && s2.rstick_x == s.rstick_x && s2.rstick_y == s.rstick_y &&
          s2.cam_yaw == s.cam_yaw && s2.input_seq == s.input_seq, "state round trip");
    for (int i = 0; i < 100; i++) {   /* random states */
        coop_state r = mk((float)(int32_t)rnd() / 100.0f, (float)(int32_t)rnd() / 1000.0f);
        r.buttons = (uint16_t)rnd(); r.hero_id = rnd(); r.stick_x = (int8_t)rnd(); r.anim_clip = (uint16_t)rnd();
        h.seq = rnd();
        coop_net_pkt_encode(p, &h, &r); coop_net_pkt_decode(p, sizeof p, &h2, &s2);
        CHECK(r.x == s2.x && r.vx == s2.vx && r.buttons == s2.buttons && r.hero_id == s2.hero_id &&
              r.stick_x == s2.stick_x && r.anim_clip == s2.anim_clip && h2.seq == h.seq, "random round trip %d", i);
    }
    coop_net_pkt_encode(p, &h, &s);
    memcpy(q, p, sizeof p); q[0] ^= 1;
    CHECK(coop_net_pkt_decode(q, sizeof q, &h2, &s2) == COOP_NET_E_MAGIC, "bad magic");
    memcpy(q, p, sizeof p); q[4] = 1;
    CHECK(coop_net_pkt_decode(q, sizeof q, &h2, &s2) == COOP_NET_E_VERSION, "version 1 refused");
    memcpy(q, p, sizeof p); q[4] = 3;
    CHECK(coop_net_pkt_decode(q, sizeof q, &h2, &s2) == COOP_NET_E_VERSION, "version 3 refused");
    CHECK(coop_net_pkt_decode(p, COOP_NET_PKT_SIZE - 1, &h2, &s2) == COOP_NET_E_SIZE, "short");
    CHECK(coop_net_pkt_decode(p, COOP_NET_PKT_SIZE + 1, &h2, &s2) == COOP_NET_E_SIZE, "long");
    CHECK(coop_net_pkt_decode(p, 64, &h2, &s2) == COOP_NET_E_SIZE, "a 64-byte version 1 packet");
    for (int i = 4; i < (int)COOP_NET_PKT_SIZE - 2; i++) {   /* every payload byte is covered by the checksum */
        memcpy(q, p, sizeof p); q[i] ^= 0x5A;
        CHECK(coop_net_pkt_decode(q, sizeof q, &h2, &s2) != 0, "flip byte %d accepted", i);
    }
    s.x = NAN;
    CHECK(coop_net_pkt_encode(p, &h, &s) == COOP_NET_E_NAN, "NaN refused on encode");
    s.x = 1; s.vy = INFINITY;
    CHECK(coop_net_pkt_encode(p, &h, &s) == COOP_NET_E_NAN, "Inf refused on encode");
    s.vy = 0; s.cam_yaw = NAN;
    CHECK(coop_net_pkt_encode(p, &h, &s) == COOP_NET_E_NAN, "NaN camera yaw refused on encode");
}

/* version 2: camera yaw quantized to 2*pi/65536, wrapped into (-pi, pi] */
static void test_v2_fields(void) {
    uint8_t p[COOP_NET_PKT_SIZE]; coop_net_hdr h, h2; coop_state s = mk(0, 0), o;
    float worst = 0;
    printf("version 2 fields\n");
    memset(&h, 0, sizeof h);
    for (int i = 0; i < 20000; i++) {
        s.cam_yaw = ((float)(rnd() % 2000001u) / 1000000.0f - 1.0f) * 3.14159265f;
        s.rstick_x = (int8_t)rnd(); s.rstick_y = (int8_t)rnd(); s.input_seq = (uint16_t)rnd();
        coop_net_pkt_encode(p, &h, &s);
        if (coop_net_pkt_decode(p, sizeof p, &h2, &o) != 0) { CHECK(0, "decode %d", i); break; }
        float e = fabsf(coop_angle_wrap(o.cam_yaw - s.cam_yaw));
        if (e > worst) worst = e;
        if (o.rstick_x != s.rstick_x || o.rstick_y != s.rstick_y || o.input_seq != s.input_seq) { CHECK(0, "fields %d", i); break; }
    }
    CHECK(worst < 1e-4f, "yaw quantization error %g rad", (double)worst);
    s.cam_yaw = 3.2f;    /* past pi: comes back as the same direction */
    coop_net_pkt_encode(p, &h, &s); coop_net_pkt_decode(p, sizeof p, &h2, &o);
    CHECK(fabsf(o.cam_yaw - (3.2f - 6.28318531f)) < 1e-4f, "yaw 3.2 -> %f", (double)o.cam_yaw);
    s.cam_yaw = -7.0f;
    coop_net_pkt_encode(p, &h, &s); coop_net_pkt_decode(p, sizeof p, &h2, &o);
    CHECK(fabsf(coop_angle_wrap(o.cam_yaw + 7.0f)) < 1e-4f && o.cam_yaw > -3.1416f && o.cam_yaw <= 3.1416f, "yaw -7 -> %f", (double)o.cam_yaw);
}

/* the input path: newest packet, no delay; taps between two reads are not lost */
static void test_latest(void) {
    coop_net_t* n = coop_net_test_open_offline();
    coop_state s = mk(100.0f, 0), o; uint32_t age = 0; uint64_t rx = 0;
    printf("latest (input path)\n");
    CHECK(coop_net_latest_h(n, &o, 1000, &age, &rx) == 0 && rx == 0, "empty");
    s.buttons = 0x0020; s.input_seq = 1; inject(n, 1, 1000, &s, 5000);
    s.buttons = 0x0000; s.input_seq = 2; s.x = 101.0f; inject(n, 2, 1016, &s, 5016);
    CHECK(coop_net_latest_h(n, &o, 5020, &age, &rx) == 1, "have");
    CHECK(o.x == 101.0f && o.input_seq == 2 && age == 4 && rx == 2, "newest x=%f seq=%u age=%u rx=%llu", (double)o.x, o.input_seq, age, (unsigned long long)rx);
    CHECK(o.buttons == 0x0020, "tap between reads kept: 0x%04X", o.buttons);
    CHECK(coop_net_latest_h(n, &o, 5030, &age, NULL) == 1 && o.buttons == 0, "tap reported once: 0x%04X", o.buttons);
    s.buttons = 0x0040; s.input_seq = 9; inject(n, 1, 990, &s, 5040);   /* old packet: not newest, not a tap */
    CHECK(coop_net_latest_h(n, &o, 5041, &age, NULL) == 1 && o.input_seq == 2 && o.buttons == 0, "out of order ignored");
    CHECK(coop_net_latest_h(n, &o, 5016 + 2000, &age, NULL) == 1 && age == 2000, "alive at 2000 ms");
    CHECK(coop_net_latest_h(n, &o, 5016 + 2001, &age, NULL) == 0, "silent after 2 s");
    coop_net_close(n);

    n = coop_net_test_open_offline();   /* sender side: a press published between two sends goes out */
    s.buttons = 0x0020; coop_net_publish_h(n, &s);
    s.buttons = 0x0000; coop_net_publish_h(n, &s);
    CHECK(coop_net_test_pending(n, &o) && o.buttons == 0x0020, "pending keeps the tap: 0x%04X", o.buttons);
    coop_net_close(n);
}

/* ---- coop_follow ------------------------------------------------------------ */
static float frand(float a, float b) { return a + (b - a) * (float)(rnd() % 1000001u) / 1000000.0f; }

static void test_stick_math(void) {
    float worst = 0, worst_u8 = 0;
    printf("stick rotation\n");
    for (int i = 0; i < 10000; i++) {
        float sx = frand(-1, 1), sy = frand(-1, 1), a = frand(-7, 7), b = frand(-7, 7), x1, y1, x2, y2;
        coop_stick_rotate(sx, sy, a, b, &x1, &y1);
        coop_stick_rotate(x1, y1, b, a, &x2, &y2);
        float e = fabsf(x2 - sx) + fabsf(y2 - sy);
        if (e > worst) worst = e;
        /* the world direction is the same through both cameras */
        float w1x, w1y, w2x, w2y;
        coop_stick_to_world(sx, sy, a, &w1x, &w1y); coop_stick_to_world(x1, y1, b, &w2x, &w2y);
        if (fabsf(w1x - w2x) + fabsf(w1y - w2y) > 1e-4f) { CHECK(0, "world direction changed %d", i); break; }
        /* the game's angle: atan2(-sx, sy) + yaw */
        if (sx * sx + sy * sy > 0.01f) {
            float want = coop_angle_wrap(atan2f(-sx, sy) + a), got = atan2f(w1y, w1x);
            if (fabsf(coop_angle_wrap(want - got)) > 1e-3f) { CHECK(0, "angle convention %d: want %f got %f", i, (double)want, (double)got); break; }
        }
        /* through the wire and the pad bytes: within one step */
        int8_t ix = (int8_t)lroundf(sx * 127.0f), iy = (int8_t)lroundf(-sy * 127.0f);
        float fx, fy; uint8_t lx, ly; coop_stick_from_i8(ix, iy, &fx, &fy); coop_stick_to_u8(fx, fy, &lx, &ly);
        float d = fabsf((float)coop_u8_to_i8(lx) - (float)ix) + fabsf((float)coop_u8_to_i8(ly) - (float)iy);
        if (d > worst_u8) worst_u8 = d;
    }
    CHECK(worst < 1e-4f, "rotate there and back: %g", (double)worst);
    CHECK(worst_u8 <= 0.0f, "i8 -> float -> u8 -> i8 off by %g", (double)worst_u8);
    {   /* cameras 90 deg apart: "forward" for A is "right" for B */
        float x, y; coop_stick_rotate(0.0f, 1.0f, 0.0f, 1.5707963f, &x, &y);
        CHECK(fabsf(x - 1.0f) < 1e-5f && fabsf(y) < 1e-5f, "A forward -> B (%f,%f), want right (1,0)", (double)x, (double)y);
        coop_stick_rotate(0.0f, 1.0f, 0.0f, 0.0f, &x, &y);
        CHECK(fabsf(x) < 1e-6f && fabsf(y - 1.0f) < 1e-6f, "same camera: unchanged");
        uint8_t lx, ly; coop_stick_to_u8(0.0f, 1.0f, &lx, &ly);
        CHECK(lx == 128 && ly == 1, "stick up = raw y 1 (y down +): %u,%u", lx, ly);
        coop_stick_to_u8(5.0f, -5.0f, &lx, &ly);
        CHECK(lx == 255 && ly == 255, "clamped: %u,%u", lx, ly);
    }
}

static void test_buttons(void) {
    coop_btn_t b; coop_btn_init(&b);
    uint32_t t = 1000; int held = 0, stuck = 0;
    printf("buttons\n");
    /* a one-frame tap: down in one 16 ms sample, then up */
    CHECK(coop_btn_step(&b, 0x0020, 5, t) == 0x0020, "tap down");
    for (t = 1016; t < 1200; t += 16) if (coop_btn_step(&b, 0x0000, 5, t) & 0x0020) held = (int)(t - 1000);
    CHECK(held >= 32 && held < (int)COOP_BTN_MIN_HOLD_MS, "tap held %d ms (min %u)", held, COOP_BTN_MIN_HOLD_MS);
    /* held for good, then the link goes quiet: released after COOP_BTN_STALE_MS */
    coop_btn_init(&b);
    for (uint32_t age = 0; age < 400; age += 16) if (coop_btn_step(&b, 0x0040, age, 2000 + age) & 0x0040) stuck = (int)age;
    CHECK(stuck <= (int)COOP_BTN_STALE_MS, "released after %d ms of silence", stuck);
    /* press, release, press again quickly: two separate rising edges, both seen */
    coop_btn_init(&b);
    CHECK(coop_btn_step(&b, 0x0020, 0, 3000) & 0x0020, "first");
    CHECK(coop_btn_step(&b, 0x0000, 0, 3100) == 0, "released between");
    CHECK(coop_btn_step(&b, 0x0020, 0, 3116) & 0x0020, "second");
    /* the 32-bit ms clock past 2^31 (24.9 days of uptime) and across its wrap (49.7 days):
     * nothing pressed reads as nothing pressed, a tap still holds its 50 ms (BUG_HUNT C2) */
    static const uint32_t starts[] = { 0x80000010u, 0xFFFFFFF0u, 0x7FFFFFF0u };
    for (unsigned k = 0; k < sizeof starts / sizeof starts[0]; k++) {
        coop_btn_init(&b);
        const uint32_t t0 = starts[k];
        CHECK(coop_btn_step(&b, 0x0000, 0, t0) == 0, "idle at 0x%08X: nothing held", t0);
        CHECK(coop_btn_step(&b, 0x0008, 0, t0 + 16u) == 0x0008, "tap at 0x%08X", t0 + 16u);
        CHECK(coop_btn_step(&b, 0x0000, 0, t0 + 32u) == 0x0008, "still held 16 ms later");
        CHECK(coop_btn_step(&b, 0x0000, 0, t0 + 80u) == 0, "released after the hold (0x%08X)", t0 + 80u);
        CHECK(coop_btn_step(&b, 0x0000, 0, t0 + 0x80000000u) == 0, "half a wrap later: still released");
    }
}

/* A character on the receiving side: runs where its stick points through its camera, top speed
 * 800 u/s, finite acceleration; the remote runs a recorded path, its packets arrive late and
 * jittered; the clone follows with coop_follow. */
typedef struct { float x, y, z, vx, vy; } body_t;
static void body_step(body_t* b, float sx, float sy, float yaw, float dt) {
    uint8_t lx, ly; float fx, fy, wx, wy;
    coop_stick_to_u8(sx, sy, &lx, &ly);                          /* through the pad bytes */
    fx = (float)lx / 127.5f - 1.0f; fy = 1.0f - (float)ly / 127.5f;   /* the game's conversion */
    if (fx * fx + fy * fy < 0.02f * 0.02f) fx = fy = 0;
    coop_stick_to_world(fx, fy, yaw, &wx, &wy);
    float tvx = wx * 800.0f, tvy = wy * 800.0f, dvx = tvx - b->vx, dvy = tvy - b->vy;
    float dv = sqrtf(dvx * dvx + dvy * dvy), lim = 3000.0f * dt;
    if (dv > lim) { dvx *= lim / dv; dvy *= lim / dv; }
    b->vx += dvx; b->vy += dvy; b->x += b->vx * dt; b->y += b->vy * dt;
}
typedef struct { uint32_t arr, seq; coop_state s; } fpkt_t;
static int fpkt_cmp(const void* a, const void* b) { const fpkt_t* x = a; const fpkt_t* y = b; return (x->arr > y->arr) - (x->arr < y->arr); }

/* runs 20 s; teleport_at > 0 moves the remote 2000 u at that time; returns snaps, fills p95 error */
static int follow_run(uint32_t teleport_at, float* p95, int* snaps_after_tp) {
    enum { N = 1200 };
    static fpkt_t pk[N]; static float errs[N];
    body_t r = { 0, 0, 0, 0, 0 }, c = { 0, 0, 0, 0, 0 };
    const float yawA = 0.7f, yawB = -2.1f;   /* the two cameras point different ways */
    coop_follow_t f; coop_follow_init(&f);
    int ne = 0, snaps = 0, tp_done = 0; *snaps_after_tp = 0;
    /* sender: 60 Hz; the remote steers along a wavy path with stops */
    for (int i = 0; i < N; i++) {
        uint32_t t = (uint32_t)i * 1000u / 60u;
        float ph = (float)t / 1000.0f, sx = 0, sy = 0;
        if (fmodf(ph, 6.0f) < 4.5f) { float a = 0.8f * sinf(ph * 0.9f); float wx = cosf(a), wy = sinf(a); coop_world_to_stick(wx, wy, yawA, &sx, &sy); }
        if (teleport_at && t >= teleport_at && !tp_done) { r.x += 2000.0f; tp_done = 1; }
        body_step(&r, sx, sy, yawA, 1.0f / 60.0f);
        memset(&pk[i].s, 0, sizeof pk[i].s);
        pk[i].s.x = r.x; pk[i].s.y = r.y; pk[i].s.vx = r.vx; pk[i].s.vy = r.vy; pk[i].s.cam_yaw = yawA;
        pk[i].s.stick_x = (int8_t)lroundf(sx * 127.0f); pk[i].s.stick_y = (int8_t)lroundf(-sy * 127.0f);
        pk[i].arr = 100000u + t + 40u + rnd() % 31u;   /* 40 ms one way + 0..30 ms jitter */
        pk[i].seq = (uint32_t)i;
    }
    qsort(pk, N, sizeof pk[0], fpkt_cmp);
    int k = 0, have = 0; coop_state newest; uint32_t newest_arr = 0, newest_seq = 0;
    memset(&newest, 0, sizeof newest);
    for (uint32_t now = 100000u; now < 100000u + 20000u; now += 16) {
        for (; k < N && pk[k].arr <= now; k++)   /* as coop_net: a late, older packet never replaces the newest */
            if (!have || pk[k].seq > newest_seq) { newest = pk[k].s; newest_seq = pk[k].seq; newest_arr = pk[k].arr; have = 1; }
        if (!have) continue;
        coop_follow_in in; memset(&in, 0, sizeof in);
        uint32_t age = now - newest_arr; float e = (float)(age < 250 ? age : 250) / 1000.0f;
        in.now_ms = now; in.have = 1; in.remote_grounded = 1;
        in.tx = newest.x + newest.vx * e; in.ty = newest.y + newest.vy * e; in.tz = 0;
        in.cx = c.x; in.cy = c.y; in.cz = c.z; in.yaw = yawB;
        float fx, fy; coop_stick_from_i8(newest.stick_x, newest.stick_y, &fx, &fy);
        coop_stick_rotate(fx, fy, newest.cam_yaw, yawB, &in.sx, &in.sy);
        coop_follow_out out; coop_follow_step(&f, &in, &out);
        if (out.snap) { if (getenv("COOP_TEST_VERBOSE")) printf("  snap %d at %u ms err %.0f\n", out.snap, now - 100000u, (double)out.exy); snaps++; if (teleport_at && now >= 100000u + teleport_at) (*snaps_after_tp)++; c.x = in.tx; c.y = in.ty; c.vx = c.vy = 0; }
        body_step(&c, out.sx, out.sy, yawB, 0.016f);
        if (now > 101000u && ne < N && (now / 16) % 16 == 0 && !(teleport_at && now >= 100000u + teleport_at && now < 100000u + teleport_at + 1000u))
            errs[ne++] = out.exy;   /* error against the extrapolated target, the one the follower acts on */
    }
    /* p95 of the error the follower saw */
    for (int i = 1; i < ne; i++) { float v = errs[i]; int j = i - 1; while (j >= 0 && errs[j] > v) { errs[j + 1] = errs[j]; j--; } errs[j + 1] = v; }
    *p95 = ne ? errs[(ne * 95) / 100] : 1e9f;
    return snaps;
}

static void test_follow(void) {
    float p95; int after, snaps;
    printf("follow (40 ms + 0..30 ms jitter, cameras 160 deg apart)\n");
    snaps = follow_run(0, &p95, &after);
    printf("  free run: p95 error %.0f u, snaps %d\n", (double)p95, snaps);
    CHECK(snaps == 0, "free run snapped %d times", snaps);
    CHECK(p95 < 150.0f, "free run p95 %.0f", (double)p95);
    snaps = follow_run(8000, &p95, &after);
    printf("  teleport 20 m at 8 s: snaps %d (after it %d)\n", snaps, after);
    CHECK(snaps == 1 && after == 1, "teleport snaps %d after %d", snaps, after);

    {   /* remote stands on a roof 600 u up, right above the clone: one snap after ~1 s, on ground only */
        coop_follow_t f; coop_follow_init(&f);
        coop_follow_in in; coop_follow_out out; memset(&in, 0, sizeof in);
        int n = 0; uint32_t first = 0;
        in.have = 1; in.tz = 600.0f; in.remote_grounded = 0;
        for (uint32_t t = 1000; t < 4000; t += 16) { in.now_ms = t; coop_follow_step(&f, &in, &out); if (out.snap) n++; }
        CHECK(n == 0, "airborne remote 600 up: %d snaps", n);
        in.remote_grounded = 1;
        for (uint32_t t = 4000; t < 8000; t += 16) {
            in.now_ms = t; coop_follow_step(&f, &in, &out);
            if (out.snap) { if (!n) first = t; n++; in.cz = in.tz; }
        }
        CHECK(n == 1 && out.ez == 0.0f, "roof: %d snaps", n);
        CHECK(first >= 4000 + COOP_FOLLOW_SNAP_Z_MS && first < 4000 + COOP_FOLLOW_SNAP_Z_MS + 40, "roof snap at +%u ms", first - 4000);
        CHECK(out.sx == 0.0f && out.sy == 0.0f, "standing on the spot: stick at rest (%f,%f)", (double)out.sx, (double)out.sy);
    }
    {   /* error hovering around the mid limit: one snap after 1.5 s, then the hold-off */
        coop_follow_t f; coop_follow_init(&f);
        coop_follow_in in; coop_follow_out out; memset(&in, 0, sizeof in);
        int n = 0; uint32_t first = 0;
        in.have = 1; in.remote_grounded = 1;
        for (uint32_t t = 1000; t < 3000; t += 16) {
            in.now_ms = t; in.tx = 230.0f + 40.0f * sinf((float)t * 0.01f);   /* 190..270: crosses 250, stays over 200 mostly */
            coop_follow_step(&f, &in, &out);
            if (out.snap) { if (!n) first = t; n++; in.cx = in.tx; }
        }
        CHECK(n <= 1, "hovering error: %d snaps", n);
        coop_follow_init(&f); n = 0;
        for (uint32_t t = 1000; t < 3000; t += 16) {
            in.now_ms = t; in.tx = 300.0f; in.cx = 0;
            coop_follow_step(&f, &in, &out);
            if (out.snap) { if (!n) first = t; n++; in.cx = in.tx; }
        }
        CHECK(n == 1 && out.snap == 0, "held 300 u off: %d snaps", n);
        CHECK(first >= 1000 + COOP_FOLLOW_SNAP_MID_MS && first < 1000 + COOP_FOLLOW_SNAP_MID_MS + 40, "mid snap at +%u ms", first - 1000);
        in.have = 0; coop_follow_step(&f, &in, &out);
        CHECK(out.sx == 0 && out.sy == 0 && !out.snap, "no link: stick at rest, no snap");
    }
}

static void test_order_wrap(void) {
    coop_net_t* n = coop_net_test_open_offline();
    coop_net_stat_t st; coop_state s = mk(0, 0);
    uint8_t junk[COOP_NET_PKT_SIZE] = {0};
    printf("out-of-order / wrap / reject\n");
    inject(n, 10, 1000, &s, 1000); inject(n, 11, 1016, &s, 1016); inject(n, 9, 984, &s, 1020);
    inject(n, 11, 1016, &s, 1021);   /* duplicate */
    inject(n, 13, 1050, &s, 1050);   /* gap of one */
    coop_net_stats_h(n, &st);
    CHECK(st.received == 3, "received=%llu", (unsigned long long)st.received);
    CHECK(st.out_of_order == 2, "ooo=%llu", (unsigned long long)st.out_of_order);
    CHECK(st.lost == 1, "lost=%llu", (unsigned long long)st.lost);
    inject(n, 12, 1033, &s, 1060);   /* the late one: ooo, and no longer counted lost */
    coop_net_stats_h(n, &st);
    CHECK(st.lost == 0 && st.out_of_order == 3, "late fix lost=%llu ooo=%llu", (unsigned long long)st.lost, (unsigned long long)st.out_of_order);
    coop_net_test_inject(n, junk, sizeof junk, 1070);
    coop_net_test_inject(n, junk, 10, 1070);
    coop_net_stats_h(n, &st);
    CHECK(st.rejected == 2, "rejected=%llu", (unsigned long long)st.rejected);
    coop_net_close(n);

    n = coop_net_test_open_offline();   /* sequence and timestamp wrap */
    inject(n, 0xFFFFFFFEu, 0xFFFFFFF0u, &s, 0xFFFFFFF0u);
    inject(n, 0xFFFFFFFFu, 0xFFFFFFFFu, &s, 0xFFFFFFFFu);
    inject(n, 0u, 16u, &s, 16u);
    inject(n, 1u, 32u, &s, 32u);
    coop_net_stats_h(n, &st);
    CHECK(st.received == 4 && st.lost == 0 && st.out_of_order == 0, "wrap rx=%llu lost=%llu ooo=%llu",
          (unsigned long long)st.received, (unsigned long long)st.lost, (unsigned long long)st.out_of_order);
    inject(n, 0xFFFFFFFFu, 0xFFFFFFFFu, &s, 40u);
    coop_net_stats_h(n, &st);
    CHECK(st.out_of_order == 1, "old seq across wrap dropped");
    coop_state o; CHECK(coop_net_remote_h(n, &o, 100) == 1, "remote across ts wrap");
    coop_net_close(n);
}

static void test_extrap_silence(void) {
    coop_net_t* n = coop_net_test_open_offline();
    coop_state s = mk(10.0f, 4.0f), o;
    printf("extrapolation / silence\n");
    CHECK(coop_net_remote_h(n, &o, 0) == 0, "empty returns 0");
    for (uint32_t i = 0; i < 10; i++) { s.x = 10.0f + 4.0f * (float)i * 0.016f; inject(n, i, 1000 + i * 16, &s, 5000 + i * 16); }
    /* last snapshot: ts 1144 (x=10.576), arrival 5144; offset 4000 -> render time = now - 100 - 4000 */
    float xl = 10.0f + 4.0f * 9 * 0.016f;
    CHECK(coop_net_remote_h(n, &o, 5144 + 100) == 1 && fabsf(o.x - xl) < 1e-4f, "at newest x=%f want %f", (double)o.x, (double)xl);
    CHECK(coop_net_remote_h(n, &o, 5144 + 200) == 1 && fabsf(o.x - (xl + 0.4f)) < 1e-4f, "extrap 100ms x=%f", (double)o.x);
    CHECK(coop_net_remote_h(n, &o, 5144 + 350) == 1 && fabsf(o.x - (xl + 1.0f)) < 1e-4f && o.vx == 4.0f, "extrap 250ms x=%f", (double)o.x);
    CHECK(coop_net_remote_h(n, &o, 5144 + 351) == 1 && fabsf(o.x - (xl + 1.0f)) < 1e-4f && o.vx == 0.0f, "frozen after 250ms x=%f", (double)o.x);
    CHECK(coop_net_remote_h(n, &o, 5144 + 1500) == 1 && fabsf(o.x - (xl + 1.0f)) < 1e-4f, "stays frozen");
    CHECK(coop_net_remote_h(n, &o, 5144 + 2000) == 1, "alive at exactly 2000 ms");
    CHECK(coop_net_remote_h(n, &o, 5144 + 2001) == 0, "silent > 2 s returns 0");
    inject(n, 10, 1160, &s, 5144 + 2500);   /* data comes back */
    CHECK(coop_net_remote_h(n, &o, 5144 + 2600) == 1, "recovers after silence");
    coop_net_close(n);
}

/* 60 Hz publisher, x = 6 u/s, 20% loss, 0..30 ms jitter (so packets also reorder). */
typedef struct { uint32_t arr, seq, ts; float x; } ev_t;
static int ev_cmp(const void* a, const void* b) {
    const ev_t* x = a; const ev_t* y = b;
    return (x->arr > y->arr) - (x->arr < y->arr);
}
static void test_lossy_link(void) {
    enum { FRAMES = 600 };
    static ev_t ev[FRAMES]; int nev = 0, delivered = 0;
    coop_net_t* n = coop_net_test_open_offline();
    coop_net_stat_t st; coop_state o;
    uint32_t base = 100000;     /* receiver clock */
    float prev = -1e9f, worst = 0, maxerr = 0;
    int samples = 0, backwards = 0, seen_ooo_expected = 0;
    uint32_t lastseq = 0, firstseq = 0; int have_first = 0;
    printf("lossy link (20%% loss, 0..30 ms jitter)\n");
    for (uint32_t i = 0; i < FRAMES; i++) {
        uint32_t ts = (uint32_t)(i * 1000u / 60u);
        if (rnd() % 100 < 20) continue;
        ev[nev].seq = i; ev[nev].ts = ts; ev[nev].x = 6.0f * (float)ts / 1000.0f;
        ev[nev].arr = base + ts + rnd() % 31; nev++;
    }
    qsort(ev, (size_t)nev, sizeof ev[0], ev_cmp);
    for (int i = 1; i < nev; i++) if (ev[i].seq < ev[i - 1].seq) seen_ooo_expected++;
    CHECK(seen_ooo_expected > 0, "test link produced no reordering");
    {
        int k = 0;
        uint32_t end = base + 10000;
        for (uint32_t now = base; now < end; now += 16) {   /* render clock ~62 Hz */
            while (k < nev && ev[k].arr <= now) {
                coop_state s = mk(ev[k].x, 6.0f);
                inject(n, ev[k].seq, ev[k].ts, &s, ev[k].arr);
                if (!have_first) { have_first = 1; firstseq = ev[k].seq; lastseq = ev[k].seq; }
                else if (ev[k].seq > lastseq) lastseq = ev[k].seq;
                delivered++; k++;
            }
            if (now > base + 400 && now < base + 9500 + 0) {
                if (!coop_net_remote_h(n, &o, now)) { CHECK(0, "remote lost at %u", now); break; }
                samples++;
                if (o.x < prev - 1e-5f) backwards++;
                if (prev > -1e8f && o.x - prev > worst) worst = o.x - prev;
                /* ideal: sender time = (now - base) - 100 ms - min jitter(~0..2) */
                { float ideal = 6.0f * ((float)(now - base) - 100.0f) / 1000.0f; float e = fabsf(o.x - ideal); if (e > maxerr) maxerr = e; }
                prev = o.x;
            }
        }
    }
    coop_net_stats_h(n, &st);
    printf("  packets delivered=%d (of %d) rx=%llu ooo=%llu lost=%llu  samples=%d  max step=%.3f u (nominal %.3f)  max |err|=%.3f u\n",
           delivered, FRAMES, (unsigned long long)st.received, (unsigned long long)st.out_of_order,
           (unsigned long long)st.lost, samples, (double)worst, 6.0 * 0.016, (double)maxerr);
    CHECK(backwards == 0, "path went backwards %d times", backwards);
    CHECK(worst < 0.5f, "worst step %f", (double)worst);
    CHECK(maxerr < 0.25f, "tracking error %f", (double)maxerr);
    CHECK(st.out_of_order > 0, "reordered packets must be dropped");
    CHECK(st.received + st.out_of_order == (uint64_t)delivered, "accounting rx+ooo=%llu delivered=%d",
          (unsigned long long)(st.received + st.out_of_order), delivered);
    CHECK(st.received + st.out_of_order + st.lost == (uint64_t)(lastseq - firstseq + 1), "rx+ooo+lost=%llu span=%u",
          (unsigned long long)(st.received + st.out_of_order + st.lost), lastseq - firstseq + 1);
    coop_net_close(n);
}

/* ---- real sockets on 127.0.0.1 --------------------------------------------- */
static int free_port(void) {
    struct sockaddr_in a; socklen_t l = sizeof a; int p;
#ifdef _WIN32
    SOCKET s;
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
#else
    int s;
#endif
    s = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(s, (struct sockaddr*)&a, sizeof a); getsockname(s, (struct sockaddr*)&a, &l);
    p = ntohs(a.sin_port);
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
    return p;
}
static void msleep(unsigned ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    usleep(ms * 1000u);
#endif
}
static int drop_every_5th(void* u, uint32_t seq) { (void)u; return seq % 5 == 4; }

static void test_loopback(void) {
    int pa = free_port(), pb = free_port();
    char to_a[32], to_b[32];
    coop_net_t *a, *b;
    coop_net_stat_t sa, sb;
    coop_state s, o;
    uint32_t t0;
    printf("loopback sockets (A = singleton, B = handle)\n");
    snprintf(to_a, sizeof to_a, "127.0.0.1:%d", pa);
    snprintf(to_b, sizeof to_b, "127.0.0.1:%d", pb);
    CHECK(coop_net_start(NULL, 0) == -1, "start with nothing is refused");
    CHECK(coop_net_start("999.1.1.1:5", 0) == -1, "bad address refused");
    CHECK(coop_net_start(to_b, pa) == 0, "start A");
    CHECK(coop_net_start(to_b, pa) == -1, "double start refused");
    b = coop_net_open(to_a, pb);
    CHECK(b != NULL, "open B");
    if (!b) { coop_net_stop(); return; }
    coop_net_test_set_drop(b, drop_every_5th, NULL);

    s = mk(0, 5.0f);
    t0 = coop_net_now_ms();
    unsigned pubs = 0;
    for (;;) {   /* both sides publish at ~250 Hz; the 60 Hz cap must hold */
        uint32_t el = coop_net_now_ms() - t0;
        if (el >= 1000) break;
        s.x = 5.0f * (float)el / 1000.0f; s.buttons = (uint16_t)(el & 0xFFFF); s.anim_clip = 42;
        coop_net_publish(&s); coop_net_publish_h(b, &s);
        pubs++;
        msleep(4);
    }
    /* a busy runner oversleeps the 4 ms (40 ms seen on macOS), and uneven gaps under 16.7 ms
     * are skipped by the cap: the floor is 2/3 of what was published, at most 40; the 60 Hz
     * ceiling is the real check */
    const unsigned long long floor_sent = pubs * 2 / 3 < 40 ? pubs * 2 / 3 : 40;
    const float last_x = s.x;
    msleep(150);
    coop_net_stats(&sa); coop_net_stats_h(b, &sb);
    printf("  A: sent=%llu rx=%llu lost=%llu ooo=%llu rtt=%d ms | B: sent=%llu rx=%llu lost=%llu ooo=%llu rtt=%d ms\n",
           (unsigned long long)sa.sent, (unsigned long long)sa.received, (unsigned long long)sa.lost, (unsigned long long)sa.out_of_order, sa.rtt_ms,
           (unsigned long long)sb.sent, (unsigned long long)sb.received, (unsigned long long)sb.lost, (unsigned long long)sb.out_of_order, sb.rtt_ms);
    CHECK(sa.sent >= floor_sent && sa.sent <= 62, "A rate cap: sent=%llu in 1.0 s (%u publishes)", (unsigned long long)sa.sent, pubs);
    CHECK(sb.sent >= floor_sent && sb.sent <= 62, "B rate cap: sent=%llu", (unsigned long long)sb.sent);
    CHECK(sb.received >= sa.sent * 2 / 3 && sb.received >= floor_sent * 2 / 3 && sb.rejected == 0,
          "B rx=%llu", (unsigned long long)sb.received);
    CHECK(sb.lost == 0, "loopback A->B lost=%llu", (unsigned long long)sb.lost);
    CHECK(sa.lost > 0 && sa.lost <= sb.sent / 5 + 2, "drop hook (every 5th) seen by A as loss=%llu", (unsigned long long)sa.lost);
    CHECK(sa.rtt_ms >= 0 && sa.rtt_ms < 60, "A rtt=%d", sa.rtt_ms);
    CHECK(sb.rtt_ms >= 0 && sb.rtt_ms < 60, "B rtt=%d", sb.rtt_ms);
    CHECK(coop_net_remote_h(b, &o, coop_net_now_ms()) == 1, "B has remote state");
    CHECK(o.anim_clip == 42 && o.vx == 5.0f && o.hero_id == 7, "fields intact over the wire");
    /* the last x sent plus at most COOP_NET_EXTRAP_MAX_MS of velocity */
    CHECK(o.x > 2.0f && o.x <= last_x + 5.0f * (float)COOP_NET_EXTRAP_MAX_MS / 1000.0f + 0.01f,
          "B remote x=%f (last sent %f)", (double)o.x, (double)last_x);

    {   /* idle keepalive: nobody publishes for 2.3 s -> ~1 Hz packets, link stays alive */
        uint64_t before = sb.sent;
        msleep(2300);
        coop_net_stats_h(b, &sb);
        CHECK(sb.sent - before >= 2 && sb.sent - before <= 3, "keepalives in 2.3 s = %llu", (unsigned long long)(sb.sent - before));
        CHECK(coop_net_remote_h(b, &o, coop_net_now_ms()) == 1, "alive on keepalive alone");
        CHECK(o.x < 5.5f && o.vx == 0.0f, "idle: frozen, x=%f", (double)o.x);
    }
    coop_net_stop();             /* A leaves: B goes silent */
    msleep(2100);
    CHECK(coop_net_remote_h(b, &o, coop_net_now_ms()) == 0, "B sees silence > 2 s");
    coop_net_close(b);
    a = NULL; (void)a;
}

int main(void) {
#ifdef _WIN32
    timeBeginPeriod(1);   /* as main.cpp does: else Sleep(n) runs to 15.6 ms and the rate checks miss */
#endif
    test_serialization();
    test_order_wrap();
    test_extrap_silence();
    test_lossy_link();
    test_loopback();
    /* after the older tests: they draw from the same random stream and expect its old order */
    test_v2_fields();
    test_latest();
    test_stick_math();
    test_buttons();
    test_follow();
    printf(g_fail ? "FAILED (%d checks)\n" : "ALL PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
