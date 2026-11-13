/* coop_video_test.c - the video path end to end on one machine: synthetic RGBA frames ->
 * cv_host_submit_rgba -> H.264 -> UDP 127.0.0.1 -> reassembly/FEC/NACK -> decoder ->
 * cv_client_take_rgba, with induced datagram loss. Prints, per phase, frames shown, PSNR
 * against the source frame, capture->shown latency and the rates, and fails on a regression.
 * Build: tests/run_coop_video_test.sh (needs FFmpeg's libavcodec). Env as coop_video.c
 * (PS3RECOMP_COOP_VENC=libx264 to force the software encoder). */
#include "../coop_compat.h"
#include "../coop_video.h"
#include "../coop_auth.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 1280
#define H 720
#define FPS 60
#define RING 256

static uint8_t* g_src;                 /* the frame being submitted */
static struct { uint32_t pts; int n; } g_map[RING];
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_stop;

/* a frame that is a function of n alone: moving gradients, bars and a checker patch, the kind
 * of edges and flats a game frame has */
static void make_frame(uint8_t* p, int n)
{
    for (int y = 0; y < H; y++) {
        uint8_t* r = p + (size_t)y * W * 4;
        for (int x = 0; x < W; x++) {
            int R = (x + 3 * n) & 255, G = (y + 2 * n) & 255, B = ((x ^ y) >> 2) & 255;
            const int bx = (x + 8 * n) % W;
            if (bx < 60) { R = 255; G = 240; B = 40; }
            if (x > 900 && x < 1100 && y > 200 && y < 400) {
                const int c = (((x + n) >> 4) ^ (y >> 4)) & 1;
                R = G = B = c ? 230 : 25;
            }
            r[x * 4 + 0] = (uint8_t)R; r[x * 4 + 1] = (uint8_t)G; r[x * 4 + 2] = (uint8_t)B; r[x * 4 + 3] = 255;
        }
    }
}

static double psnr(const uint8_t* a, const uint8_t* b, int stride_b)
{
    double se = 0;
    for (int y = 0; y < H; y++) {
        const uint8_t* ra = a + (size_t)y * W * 4;
        const uint8_t* rb = b + (size_t)y * stride_b;
        for (int x = 0; x < W * 4; x++) {
            if ((x & 3) == 3) continue;
            const int d = ra[x] - rb[x];
            se += (double)(d * d);
        }
    }
    const double mse = se / ((double)W * H * 3);
    return mse <= 1e-9 ? 99.0 : 10.0 * log10(255.0 * 255.0 / mse);
}

typedef struct { int shown; double psnr_sum, psnr_min; double lat[4096]; int nlat; } phase_res;
static phase_res g_res;

static void* consumer(void* arg)
{
    (void)arg;
    uint8_t* ref = (uint8_t*)malloc((size_t)W * H * 4);
    while (!g_stop) {
        const void* px; int w, h, stride; uint32_t pts;
        if (!cv_client_take_rgba_pts(&px, &w, &h, &stride, &pts)) { coop_sleep_us(500); continue; }
        const uint32_t now = (uint32_t)cv_now_us();
        int n = -1;
        pthread_mutex_lock(&g_mu);
        for (int i = 0; i < RING; i++) if (g_map[i].pts == pts) { n = g_map[i].n; break; }
        pthread_mutex_unlock(&g_mu);
        if (w != W || h != H || n < 0) continue;
        make_frame(ref, n);
        const double p = psnr(ref, (const uint8_t*)px, stride);
        pthread_mutex_lock(&g_mu);
        g_res.shown++;
        g_res.psnr_sum += p;
        if (p < g_res.psnr_min) g_res.psnr_min = p;
        if (g_res.nlat < 4096) g_res.lat[g_res.nlat++] = (double)(uint32_t)(now - pts) / 1000.0;
        pthread_mutex_unlock(&g_mu);
    }
    free(ref);
    return NULL;
}

static int cmpd(const void* a, const void* b) { const double x = *(const double*)a, y = *(const double*)b; return x < y ? -1 : x > y; }

static int g_fail;
static int g_n;

static cv_stats g_last_host;

static void run_phase(const char* name, float loss, int frames, double min_shown, double min_psnr, double max_p50)
{
    cv_test_set_send_loss(loss);
    pthread_mutex_lock(&g_mu);
    memset(&g_res, 0, sizeof g_res);
    g_res.psnr_min = 99.0;
    pthread_mutex_unlock(&g_mu);
    cv_stats h0, c0;
    cv_get_stats_side(1, &h0);
    cv_get_stats_side(0, &c0);
    const uint64_t t0 = cv_now_us();
    for (int i = 0; i < frames; i++, g_n++) {
        make_frame(g_src, g_n);
        const uint64_t now = cv_now_us();
        pthread_mutex_lock(&g_mu);
        g_map[g_n % RING].pts = (uint32_t)now;
        g_map[g_n % RING].n = g_n;
        pthread_mutex_unlock(&g_mu);
        cv_host_submit_rgba(g_src, W, H, W * 4, now);
        const uint64_t next = t0 + (uint64_t)(i + 1) * 1000000u / FPS;
        const uint64_t after = cv_now_us();
        if (next > after) coop_sleep_us((unsigned)(next - after));
    }
    coop_sleep_us(150000);   /* the tail: resends, the last frames */
    cv_test_set_send_loss(0);
    cv_stats h, c;
    cv_get_stats_side(1, &h);
    cv_get_stats_side(0, &c);
    pthread_mutex_lock(&g_mu);
    qsort(g_res.lat, (size_t)g_res.nlat, sizeof g_res.lat[0], cmpd);
    const double p50 = g_res.nlat ? g_res.lat[g_res.nlat / 2] : -1, p95 = g_res.nlat ? g_res.lat[g_res.nlat * 95 / 100] : -1;
    const double mean_psnr = g_res.shown ? g_res.psnr_sum / g_res.shown : 0;
    const double shown = (double)g_res.shown / frames;
    printf("%-10s loss %4.1f%% | rate %u/%u kbps queue %d ms | shown %3d/%3d (%5.1f%%) | PSNR mean %.1f dB min %.1f | latency p50 %.1f ms p95 %.1f ms"
           " | host %u kbps enc %.2f ms | client %u kbps dec %.2f ms | IDR %u lost %u nack %u resent %u fec %u dropped %u\n",
           name, loss * 100, h.target_kbps, h.max_kbps, h.queue_ms, g_res.shown, frames, shown * 100, mean_psnr, g_res.psnr_min, p50, p95,
           h.kbps, h.encode_ms, c.kbps, c.decode_ms, h.keyframes - h0.keyframes, c.frames_lost - c0.frames_lost,
           c.nacks_sent - c0.nacks_sent, h.resent - h0.resent, c.fec_recovered - c0.fec_recovered,
           c.stale_dropped - c0.stale_dropped);
    g_last_host = h;
    if (shown < min_shown) { printf("  FAIL %s: shown %.1f%% < %.1f%%\n", name, shown * 100, min_shown * 100); g_fail++; }
    if (mean_psnr < min_psnr) { printf("  FAIL %s: PSNR %.1f < %.1f\n", name, mean_psnr, min_psnr); g_fail++; }
    if (max_p50 > 0 && p50 > max_p50) { printf("  FAIL %s: latency p50 %.1f > %.1f ms\n", name, p50, max_p50); g_fail++; }
    pthread_mutex_unlock(&g_mu);
}

int main(void)
{
    const char* bp = getenv("COOP_VIDEO_TEST_PORT");
    const uint16_t port = (uint16_t)(bp ? atoi(bp) : 47311);
    g_src = (uint8_t*)malloc((size_t)W * H * 4);
    if (!g_src) return 2;
    /* sealed like a real session: the client's NACKs and reports carry the code's MAC */
    uint8_t key[CAUTH_KEY];
    cauth_key_from_code("K7QX-M2PD", key);
    cv_set_key(key);
    if (cv_client_start(port)) { printf("FAIL client start\n"); return 1; }
    cv_host_set_local_port((uint16_t)(port + 1));
    if (cv_host_start("127.0.0.1", port, W, H, FPS, 6000)) { printf("FAIL host start\n"); cv_client_stop(); return 1; }
    pthread_t th;
    pthread_create(&th, NULL, consumer, NULL);
    run_phase("warmup", 0.0f, 30, 0.0, 0.0, 0);
    cv_stats hs;
    cv_get_stats_side(1, &hs);
    printf("encoder: %s\n", hs.codec);
    run_phase("clean", 0.0f, 300, 0.95, 30.0, 40.0);
    run_phase("loss 1%", 0.01f, 300, 0.85, 30.0, 0);
    run_phase("loss 5%", 0.05f, 300, 0.50, 28.0, 0);
    run_phase("recover", 0.0f, 120, 0.90, 30.0, 40.0);

    /* the adaptive rate, through an emulated 3 Mbit/s bottleneck with an 80 ms queue: the
     * encoder comes down under it within ~2 s and the picture keeps coming */
    cv_stats a0; cv_get_stats_side(1, &a0);
    cv_test_set_link(3000, 80);
    run_phase("cap 3M", 0.0f, 150, 0.0, 0.0, 0);
    const uint32_t at_2_5s = g_last_host.target_kbps;
    run_phase("cap 3M+", 0.0f, 240, 0.85, 26.0, 0);
    const uint32_t capped = g_last_host.target_kbps;
    cv_stats a1; cv_get_stats_side(1, &a1);
    printf("  bottleneck: %u kbps after 2.5 s, %u at the end (preset %u), %u datagrams dropped by it, %u IDRs, %u rate changes\n",
           at_2_5s, capped, a1.max_kbps, cv_test_link_drops(), a1.keyframes - a0.keyframes, a1.rate_changes - a0.rate_changes);
    if (!(at_2_5s * 115 / 100 <= 3300)) { printf("  FAIL cap: %u kbps after 2.5 s (with FEC and headers over 3000)\n", at_2_5s); g_fail++; }
    if (!(capped * 115 / 100 <= 3300 && capped >= 1200)) { printf("  FAIL cap: %u kbps at the end\n", capped); g_fail++; }
    if (a1.keyframes - a0.keyframes > 8) { printf("  FAIL cap: %u IDRs\n", a1.keyframes - a0.keyframes); g_fail++; }
    /* the bottleneck goes away: back up, slowly (6%% a second after a hold), never past the preset */
    cv_test_set_link(0, 0);
    run_phase("uncapped", 0.0f, 480, 0.95, 28.0, 40.0);
    const uint32_t after8 = g_last_host.target_kbps;
    printf("  8 s after the bottleneck: %u kbps\n", after8);
    if (!(after8 > capped && after8 <= g_last_host.max_kbps)) { printf("  FAIL climb: %u -> %u\n", capped, after8); g_fail++; }
    if (after8 >= g_last_host.max_kbps && capped * 2 < g_last_host.max_kbps) { printf("  FAIL climb too fast: %u in 8 s\n", after8); g_fail++; }

    /* a 1 s burst of 20%% loss: keyframe requests come in a storm, IDRs do not */
    cv_stats b0; cv_get_stats_side(1, &b0);
    run_phase("burst 20%", 0.20f, 60, 0.0, 0.0, 0);
    run_phase("after it", 0.0f, 120, 0.80, 26.0, 0);
    cv_stats b1; cv_get_stats_side(1, &b1);
    const uint32_t idrs = b1.keyframes - b0.keyframes;
    printf("  burst: %u IDRs, %u keyframe requests held back by the pacing, rate %u kbps\n", idrs,
           b1.idr_deferred - b0.idr_deferred, b1.target_kbps);
    if (idrs > 6) { printf("  FAIL burst: %u IDRs in 3 s (pacing)\n", idrs); g_fail++; }
    if (b1.target_kbps >= b1.max_kbps && b1.rate_changes == b0.rate_changes) { printf("  FAIL burst: the rate did not move\n"); g_fail++; }

    /* M5: a stranger's unsealed keyframe requests: nothing happens */
    { cv_stats k0; cv_get_stats_side(1, &k0);
      coop_sock_t r = coop_udp_open();
      struct sockaddr_in to; memset(&to, 0, sizeof to);
      to.sin_family = AF_INET; to.sin_addr.s_addr = htonl(INADDR_LOOPBACK); to.sin_port = htons((uint16_t)(port + 1));
      uint8_t kr[8] = { 0x43, 0x56, CV_T_KEYREQ, 0, 0, 0, 0, 0 };
      for (int i = 0; i < 50; i++) coop_sendto(r, kr, sizeof kr, &to);
      coop_sock_close(r);
      run_phase("stranger", 0.0f, 60, 0.9, 26.0, 0);
      cv_stats k1; cv_get_stats_side(1, &k1);
      printf("  50 unsealed KEYREQs: %u IDRs\n", k1.keyframes - k0.keyframes);
      if (k1.keyframes - k0.keyframes > 1) { printf("  FAIL stranger: %u IDRs\n", k1.keyframes - k0.keyframes); g_fail++; } }
    g_stop = 1;
    pthread_join(th, NULL);
    cv_host_stop();
    cv_client_stop();
    free(g_src);
    printf(g_fail ? "coop_video_test: %d FAILED\n" : "coop_video_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
