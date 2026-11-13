/* coop_audio_test.c - the friend's sound (coop_audio.c).
 *
 * Part 1, on a virtual clock (deterministic, no sockets): a 440 Hz tone mixed in 256-frame blocks
 * -> Opus -> a simulated network (delay, jitter, random loss, a 20% burst like the ROG Ally's
 * first session, a 300 ms outage) -> the jitter buffer -> a simulated device pulling 256 frames
 * at its own clock (also 0.3% fast). Checks sound vs picture (|drift| < CA_SYNC_MS against a fake
 * video delay), underruns, that the tone comes out at its level, and that the buffer follows
 * a picture that is much later.
 * Part 2, real time over 127.0.0.1: the same through coop_video's socket (cv_host_send_aux ->
 * the client's receive thread). Build: tests/run_coop_video_test.sh (FFmpeg + libopus). */
#include "../coop_compat.h"
#include "../coop_audio.h"
#include "../coop_video.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("  FAIL %s:%d: %s -- ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define BLOCK 256
static const double k_pi = 3.14159265358979323846;

/* ---- the simulated network ------------------------------------------------------------- */
#define NQ 4096
typedef struct { uint64_t at; size_t n; uint8_t d[CV_DGRAM]; } pkt;
static pkt* g_q;
static int g_qn;
static uint64_t g_now;               /* the virtual clock, us (host and friend share it) */
static uint32_t g_rng = 777;
static double rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return (double)(g_rng % 1000000u) / 1e6; }

typedef struct {
    const char* name;
    int base_ms, jitter_ms;
    double loss;
    int burst_from_ms, burst_to_ms; double burst_loss;
    double device_skew;              /* the device's clock vs the host's: 0.003 = 0.3% fast */
    int video_extra_ms;              /* the picture's delay over the network's */
    int outage_from_ms, outage_to_ms;
} scenario;
static const scenario* g_sc;

static void sink(const uint8_t* p, size_t n, uint64_t now_us)
{
    const double t_ms = (double)now_us / 1000.0;
    double loss = g_sc->loss;
    if (t_ms >= g_sc->burst_from_ms && t_ms < g_sc->burst_to_ms) loss = g_sc->burst_loss;
    if (t_ms >= g_sc->outage_from_ms && t_ms < g_sc->outage_to_ms) loss = 1.0;
    if (rnd() < loss || g_qn >= NQ) return;
    pkt* k = &g_q[g_qn++];
    k->at = now_us + (uint64_t)g_sc->base_ms * 1000u + (uint64_t)(rnd() * g_sc->jitter_ms * 1000.0);
    k->n = n;
    memcpy(k->d, p, n);
}

static int fake_vclock(uint32_t* transit_us)
{
    *transit_us = (uint32_t)((g_sc->base_ms + g_sc->video_extra_ms) * 1000);
    return 1;
}

static void run_virtual(const scenario* sc, int seconds, int expect_underruns_max, int check_level)
{
    g_sc = sc;
    g_qn = 0;
    g_now = 1000000u;   /* not 0: a real clock never starts there */
    ca_test_host_sink(sink, 1);
    ca_test_set_device_ms(10);
    ca_set_video_clock(fake_vclock);
    ca_host_start();
    ca_client_start_ex(0);
    float blk[BLOCK * 2], out[BLOCK * 2];
    uint64_t next_mix = g_now, next_pull = g_now + 20000u, next_stat = g_now + 1000000u;
    const double pull_period = 1e6 * BLOCK / CA_RATE / (1.0 + sc->device_skew);
    double pull_acc = (double)next_pull;
    uint64_t phase = 0;
    int nstat = 0, out_of_sync = 0, worst = 0, buf_min = 1 << 30, buf_max = 0;
    double sq = 0; long nsq = 0; long short_pulls = 0, pulls = 0;
    const uint64_t end = g_now + (uint64_t)seconds * 1000000u;
    while (g_now < end) {
        if (g_now >= next_mix) {
            for (int i = 0; i < BLOCK; i++, phase++) {
                const float v = (float)(0.5 * sin(2.0 * k_pi * 440.0 * (double)phase / CA_RATE));
                blk[2 * i] = v; blk[2 * i + 1] = v;
            }
            ca_host_submit(blk, BLOCK, g_now);
            next_mix += 1000000u * BLOCK / CA_RATE;
        }
        /* deliver what is due, in arrival order (jitter reorders) */
        for (;;) {
            int best = -1;
            for (int i = 0; i < g_qn; i++) if (g_q[i].at <= g_now && (best < 0 || g_q[i].at < g_q[best].at)) best = i;
            if (best < 0) break;
            ca_client_on_packet(g_q[best].d, (long)g_q[best].n, g_q[best].at);
            g_q[best] = g_q[--g_qn];
        }
        if (g_now >= next_pull) {
            const int got = ca_client_pull(out, BLOCK, g_now);
            pulls++;
            if (got < BLOCK) short_pulls++;
            if (g_now > 1000000u + 2000000u)   /* after 1 s of warm-up */
                for (int i = 0; i < got; i++) { sq += (double)out[2 * i] * out[2 * i]; nsq++; }
            pull_acc += pull_period;
            next_pull = (uint64_t)pull_acc;
        }
        if (g_now >= next_stat) {
            next_stat += 100000u;
            ca_stats st; ca_get_stats_side(0, &st);
            const double t_ms = (double)(g_now - 1000000u) / 1000.0;
            const int settling = (sc->outage_to_ms && t_ms >= sc->outage_from_ms && t_ms < sc->outage_to_ms + 1500) ||
                                 t_ms < 2000;
            if (!settling && st.drift_ms != INT32_MIN) {
                nstat++;
                const int ad = st.drift_ms < 0 ? -st.drift_ms : st.drift_ms;
                if (ad > worst) worst = ad;
                if (ad >= CA_SYNC_MS) out_of_sync++;
                if (st.buffer_ms < buf_min) buf_min = st.buffer_ms;
                if (st.buffer_ms > buf_max) buf_max = st.buffer_ms;
            }
        }
        g_now += 500u;
    }
    ca_stats st; ca_get_stats_side(0, &st);
    const double rms = nsq ? sqrt(sq / (double)nsq) : 0;
    printf("%-22s drift worst %3d ms (%d/%d over %d) | buffer %d..%d ms, target %d, jitter %d | packets %u lost %u "
           "(copy %u, concealed %u) late %u | underruns %u, %u ms dropped, short pulls %ld/%ld | rms %.3f\n",
           sc->name, worst, out_of_sync, nstat, CA_SYNC_MS, buf_min, buf_max, st.target_ms, st.jitter_ms, st.packets,
           st.lost, st.recovered, st.concealed, st.late, st.underruns, st.dropped_ms, short_pulls, pulls, rms);
    CHECK(nstat > 0 && out_of_sync * 20 <= nstat, "%s: out of sync %d of %d", sc->name, out_of_sync, nstat);
    CHECK((int)st.underruns <= expect_underruns_max, "%s: underruns %u > %d", sc->name, st.underruns, expect_underruns_max);
    if (check_level) CHECK(rms > 0.30 && rms < 0.40, "%s: the tone's level %.3f (0.354)", sc->name, rms);
    ca_client_stop();
    ca_host_stop();
}

/* ---- real time over the video's socket -------------------------------------------------- */
static volatile int g_rt_stop;
static void* rt_mixer(void* arg)
{
    (void)arg;
    float blk[BLOCK * 2];
    uint64_t phase = 0, next = cv_now_us();
    while (!g_rt_stop) {
        for (int i = 0; i < BLOCK; i++, phase++) {
            const float v = (float)(0.5 * sin(2.0 * k_pi * 440.0 * (double)phase / CA_RATE));
            blk[2 * i] = v; blk[2 * i + 1] = v;
        }
        ca_host_submit(blk, BLOCK, cv_now_us());
        next += 1000000u * BLOCK / CA_RATE;
        const uint64_t now = cv_now_us();
        if (next > now) coop_sleep_us((unsigned)(next - now));
    }
    return NULL;
}

static void run_realtime(void)
{
    printf("real time, 127.0.0.1, through the video's socket\n");
    const uint16_t port = 47331;
    if (cv_client_start(port)) { CHECK(0, "client"); return; }
    cv_host_set_local_port((uint16_t)(port + 1));
    if (cv_host_start("127.0.0.1", port, 640, 360, 30, 2000)) { CHECK(0, "host"); cv_client_stop(); return; }
    ca_test_host_sink(NULL, 0);
    ca_test_set_device_ms(10);
    ca_set_video_clock(NULL);
    ca_host_start();
    ca_client_start_ex(0);
    pthread_t th;
    g_rt_stop = 0;
    pthread_create(&th, NULL, rt_mixer, NULL);
    float out[BLOCK * 2];
    double sq = 0; long nsq = 0;
    const uint64_t t0 = cv_now_us();
    uint64_t next = t0 + 30000u;
    while (cv_now_us() - t0 < 2500000u) {
        const uint64_t now = cv_now_us();
        if (now < next) { coop_sleep_us((unsigned)(next - now)); continue; }
        const int got = ca_client_pull(out, BLOCK, now);
        if (now - t0 > 700000u) for (int i = 0; i < got; i++) { sq += (double)out[2 * i] * out[2 * i]; nsq++; }
        next += 1000000u * BLOCK / CA_RATE;
    }
    g_rt_stop = 1;
    pthread_join(th, NULL);
    ca_stats c, h;
    ca_get_stats_side(0, &c);
    ca_get_stats_side(1, &h);
    const double rms = nsq ? sqrt(sq / (double)nsq) : 0;
    printf("  host sent %u packets at %u kbps; friend got %u (lost %u), buffer %d ms (target %d), underruns %u, rms %.3f\n",
           h.packets, h.kbps, c.packets, c.lost, c.buffer_ms, c.target_ms, c.underruns, rms);
    CHECK(c.packets + 5 >= h.packets && c.packets > 200, "packets %u of %u", c.packets, h.packets);
    CHECK(c.underruns <= 2, "underruns %u", c.underruns);
    CHECK(rms > 0.30 && rms < 0.40, "the tone's level %.3f", rms);
    CHECK(h.kbps > 60 && h.kbps < 400, "rate %u kbps (96 kbps Opus, each frame twice, headers)", h.kbps);
    ca_client_stop();
    ca_host_stop();
    cv_host_stop();
    cv_client_stop();
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    g_q = (pkt*)calloc(NQ, sizeof *g_q);
    if (!g_q) return 2;
    static const scenario sc[] = {
        { "clean (5 ms)",          5,  1, 0.00,    0,    0, 0.0,  0.0,    15, 0, 0 },
        /* the picture rides the same jitter (its mean, 15 ms) plus decode and its own wait */
        { "jitter 30 ms",         10, 30, 0.00,    0,    0, 0.0,  0.0,    35, 0, 0 },
        { "5% random loss",        5,  2, 0.05,    0,    0, 0.0,  0.0,    15, 0, 0 },
        { "20% burst for 1 s",     5,  2, 0.00, 4000, 5000, 0.20, 0.0,    15, 0, 0 },
        { "device 0.3% fast",      5,  2, 0.00,    0,    0, 0.0,  0.003,  15, 0, 0 },
        { "device 0.3% slow",      5,  2, 0.00,    0,    0, 0.0, -0.003,  15, 0, 0 },
        { "picture 150 ms later",  5,  2, 0.00,    0,    0, 0.0,  0.0,   150, 0, 0 },
        { "300 ms outage",         5,  2, 0.00,    0,    0, 0.0,  0.0,    15, 5000, 5300 },
    };
    printf("virtual clock (10 s each)\n");
    run_virtual(&sc[0], 10, 0, 1);
    run_virtual(&sc[1], 10, 1, 1);
    run_virtual(&sc[2], 10, 2, 1);
    run_virtual(&sc[3], 10, 2, 0);
    run_virtual(&sc[4], 10, 0, 1);
    run_virtual(&sc[5], 10, 1, 1);
    run_virtual(&sc[6], 10, 0, 1);
    run_virtual(&sc[7], 10, 2, 0);
    run_realtime();
    free(g_q);
    printf(g_fail ? "coop_audio_test: %d FAILED\n" : "coop_audio_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
