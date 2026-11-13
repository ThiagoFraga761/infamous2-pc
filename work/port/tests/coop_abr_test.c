/* coop_abr_test.c - the adaptive video rate (cv_abr in coop_video.c) against simulated paths:
 * clean, a bandwidth cap with a drop-tail queue, a 20% loss burst (the ROG Ally's Wi-Fi in the
 * first real session), random 1% loss, reports that stop, RTT growth. Pure: one report every
 * 100 ms on a virtual clock, no sockets, no FFmpeg. Build: the liftless CMake (ctest -R coop_abr)
 * or tests/run_coop_video_test.sh. */
#include "../coop_video.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("  FAIL %s:%d: %s -- ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define TICK_US 100000u      /* one report */
#define OVERHEAD 1.15        /* FEC 1/8 + IP/UDP headers over the encoder's rate */

static uint32_t s_rng = 12345u;
static double rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return (double)(s_rng % 1000000u) / 1e6; }

/* a path: capacity (0 = none), queue limit, random loss, extra RTT */
typedef struct { int cap_kbps, queue_limit_ms; double loss; int rtt_ms; double queue_ms; } path;

/* one 100 ms interval of sending at the controller's rate through the path */
static cv_abr_fb step(const cv_abr* a, path* p)
{
    cv_abr_fb fb;
    memset(&fb, 0, sizeof fb);
    const double send_kbps = a->kbps * OVERHEAD;
    const double dgrams = send_kbps * 1000.0 / 8.0 / 1200.0 * 0.1;   /* ~1200-byte datagrams */
    double got_frac = 1.0, recv_kbps = send_kbps;
    if (p->cap_kbps > 0) {
        /* the queue fills at (send - cap) and drains at cap; over the limit, the excess drops */
        p->queue_ms += (send_kbps - p->cap_kbps) / p->cap_kbps * 100.0;
        if (p->queue_ms < 0) p->queue_ms = 0;
        if (p->queue_ms > p->queue_limit_ms) {
            p->queue_ms = p->queue_limit_ms;
            got_frac = p->cap_kbps / send_kbps;
            recv_kbps = p->cap_kbps;
        }
    }
    got_frac *= 1.0 - p->loss;
    recv_kbps *= 1.0 - p->loss;
    fb.expected = (uint32_t)dgrams;
    uint32_t got = 0;
    for (uint32_t i = 0; i < fb.expected; i++) if (rnd() < got_frac) got++;
    fb.received = got;
    fb.bytes = (uint32_t)(recv_kbps * 1000.0 / 8.0 * 0.1);
    fb.interval_us = TICK_US;
    fb.queue_ms = (int)p->queue_ms;
    fb.rtt_ms = 2 + p->rtt_ms + (int)p->queue_ms;
    return fb;
}

static void test_clean(void)
{
    printf("clean path: stays at the preset\n");
    cv_abr a; uint64_t t = 1000000u;
    cv_abr_init(&a, 10000, t);
    path p = { 0, 0, 0, 0, 0 };
    for (int i = 0; i < 300; i++) { t += TICK_US; cv_abr_fb fb = step(&a, &p); cv_abr_update(&a, &fb, t); }
    CHECK(a.kbps == 10000 && a.decreases == 0, "kbps %d, %u cuts", a.kbps, a.decreases);
    CHECK(a.min_kbps == 1250, "floor %d", a.min_kbps);
}

static void test_cap(void)
{
    printf("bandwidth cap 4 Mbit/s under a 10 Mbit/s preset\n");
    cv_abr a; uint64_t t = 1000000u;
    cv_abr_init(&a, 10000, t);
    path p = { 4000, 100, 0, 0, 0 };
    int converged_at = -1, lossy_after = 0, n_after = 0, minv = 1 << 30, maxv = 0;
    for (int i = 0; i < 400; i++) {
        t += TICK_US;
        cv_abr_fb fb = step(&a, &p);
        cv_abr_update(&a, &fb, t);
        if (converged_at < 0 && a.kbps * OVERHEAD <= p.cap_kbps * 1.02) converged_at = i;
        if (i >= 50) {
            n_after++;
            if (fb.expected && (double)(fb.expected - fb.received) / fb.expected > 0.05) lossy_after++;
            if (a.kbps < minv) minv = a.kbps;
            if (a.kbps > maxv) maxv = a.kbps;
        }
    }
    printf("  under the cap after %.1f s; then %d..%d kbps, %d of %d intervals lossy, %u cuts %u climbs\n",
           converged_at / 10.0, minv, maxv, lossy_after, n_after, a.decreases, a.increases);
    CHECK(converged_at >= 0 && converged_at <= 30, "under the cap within 3 s (%d)", converged_at);
    CHECK(lossy_after * 10 <= n_after, "lossy intervals after 5 s: %d of %d", lossy_after, n_after);
    CHECK(minv * OVERHEAD >= p.cap_kbps * 0.45, "not collapsed: min %d kbps", minv);
}

static void test_burst(void)
{
    printf("20%% loss for 1 s (the first real session's burst), then clean\n");
    cv_abr a; uint64_t t = 1000000u;
    cv_abr_init(&a, 10000, t);
    path p = { 0, 0, 0, 0, 0 };
    for (int i = 0; i < 50; i++) { t += TICK_US; cv_abr_fb fb = step(&a, &p); cv_abr_update(&a, &fb, t); }
    p.loss = 0.20;
    for (int i = 0; i < 10; i++) { t += TICK_US; cv_abr_fb fb = step(&a, &p); cv_abr_update(&a, &fb, t); }
    const int low = a.kbps;
    p.loss = 0;
    int at2s = 0, prev = a.kbps, back = -1, worst_step = 0;
    for (int i = 0; i < 600; i++) {
        t += TICK_US;
        cv_abr_fb fb = step(&a, &p);
        cv_abr_update(&a, &fb, t);
        if (i == 20) at2s = a.kbps;
        if (a.kbps > prev && (a.kbps - prev) * 100 / prev > worst_step) worst_step = (a.kbps - prev) * 100 / prev;
        prev = a.kbps;
        if (back < 0 && a.kbps == a.max_kbps) back = i;
    }
    printf("  during the burst down to %d kbps; 2 s later %d; back to %d after %.1f s; biggest step +%d%%\n",
           low, at2s, a.max_kbps, back / 10.0, worst_step);
    CHECK(low <= 7000, "the burst lowered the rate (%d)", low);
    CHECK(low >= a.min_kbps, "not below the floor (%d)", low);
    CHECK(at2s == low, "no climb during the hold (%d -> %d)", low, at2s);
    CHECK(back > 40 && back < 450, "slow climb back: %.1f s", back / 10.0);
    CHECK(worst_step <= 7, "steps of at most ~6%% (%d%%)", worst_step);
}

static void test_random_loss(void)
{
    printf("1%% random loss (a Wi-Fi that drops now and then): no cut\n");
    cv_abr a; uint64_t t = 1000000u;
    cv_abr_init(&a, 6000, t);
    path p = { 0, 0, 0.01, 0, 0 };
    for (int i = 0; i < 300; i++) { t += TICK_US; cv_abr_fb fb = step(&a, &p); cv_abr_update(&a, &fb, t); }
    CHECK(a.kbps == 6000, "kbps %d (%u cuts)", a.kbps, a.decreases);
}

static void test_missing(void)
{
    printf("reports stop: cut\n");
    cv_abr a; uint64_t t = 1000000u;
    cv_abr_init(&a, 10000, t);
    cv_abr_fb fb; memset(&fb, 0, sizeof fb); fb.queue_ms = fb.rtt_ms = -1; fb.missing = 1;
    t += 1100000u;
    CHECK(cv_abr_update(&a, &fb, t) == 1 && a.kbps == 7000, "first missing: %d", a.kbps);
    t += 100000u;
    CHECK(cv_abr_update(&a, &fb, t) == 0, "not again within 300 ms");
    t += 500000u;
    cv_abr_update(&a, &fb, t);
    CHECK(a.kbps == 4900, "again after 500 ms: %d", a.kbps);
    for (int i = 0; i < 20; i++) { t += 500000u; cv_abr_update(&a, &fb, t); }
    CHECK(a.kbps == a.min_kbps, "down to the floor: %d", a.kbps);
}

static void test_rtt(void)
{
    printf("RTT grows by 100 ms (a queue the receiver cannot see): down\n");
    cv_abr a; uint64_t t = 1000000u;
    cv_abr_init(&a, 10000, t);
    path p = { 0, 0, 0, 0, 0 };
    for (int i = 0; i < 30; i++) { t += TICK_US; cv_abr_fb fb = step(&a, &p); cv_abr_update(&a, &fb, t); }
    p.rtt_ms = 100;
    for (int i = 0; i < 10; i++) { t += TICK_US; cv_abr_fb fb = step(&a, &p); cv_abr_update(&a, &fb, t); }
    CHECK(a.kbps < 10000, "kbps %d", a.kbps);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    test_clean();
    test_cap();
    test_burst();
    test_random_loss();
    test_missing();
    test_rtt();
    if (g_fail) { printf("coop_abr_test: %d FAILED\n", g_fail); return 1; }
    printf("coop_abr_test: all passed\n");
    return 0;
}
