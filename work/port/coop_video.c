/* coop_video.c - the video half of online co-op in the host's world (coop_remote.h, coop_video.h,
 * docs/coop/REMOTE_VIDEO.md). C gnu11; Linux, Windows (MinGW-w64), macOS.
 *
 * Host:   the renderer hands P2's view (tag-1 frames, rsx_capture.h) as RGBA8, already scaled on the
 *         GPU and read back without a wait -> cv_host_submit_rgba copies it and wakes the encoder
 *         thread -> RGBA to NV12/I420 -> H.264 (libavcodec: hardware first, libx264 last) -> each
 *         access unit cut into <= 1200-byte datagrams, one XOR parity datagram per FEC group,
 *         paced -> UDP. A second thread answers the client: NACKs (resend from the last 8 frames),
 *         keyframe requests, reports (loss, kbps, latency), hellos (learn the NAT'd address).
 * Client: receive thread: reassemble, FEC, NACK a gap, wait at most one frame for it (jitter
 *         buffer), else skip it, drop until a keyframe and ask for one -> decoder thread (GPU
 *         first, software fallback) -> 4:2:0 triple buffer -> cv_present_frame (SDL2 window, a
 *         YUV texture: the GPU converts) / cv_client_take_rgba (converted on the caller's thread).
 *
 * Without FFmpeg at build time (COOP_HAVE_FFMPEG unset) everything links and logs why there is
 * no video; the presenter still opens its window.
 * CV_STANDALONE: no renderer (the loopback test). CV_NO_PRESENTER: no SDL. */
#include "coop_compat.h"   /* first: winsock2.h before anything pulls in windows.h */
#include "coop_video.h"
#include "coop_auth.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#  include <ws2tcpip.h>
#else
#  include <fcntl.h>
#  include <netdb.h>
#  include <sys/select.h>
#endif

#ifdef COOP_HAVE_FFMPEG
#  include <libavcodec/avcodec.h>
#  include <libavutil/hwcontext.h>
#  include <libavutil/opt.h>
#  include <libavutil/pixdesc.h>
#endif

/* the renderer's capture (the toolkit fork's libs/video/rsx_capture.h); a toolkit without it
 * builds too, and the host then has nothing to send */
#if !defined(CV_STANDALONE) && defined(__has_include)
#  if __has_include("rsx_capture.h")
#    include "rsx_capture.h"
#    define CV_HAVE_CAPTURE 1
#  endif
#endif

#ifndef CV_NO_PRESENTER
#  include <SDL2/SDL.h>
#endif

/* without FFmpeg the transport is compiled but never started */
#ifdef COOP_HAVE_FFMPEG
#  define CV_MAYBE_UNUSED
#else
#  define CV_MAYBE_UNUSED __attribute__((unused))
#endif

#define CV_LOG(...) do { fprintf(stderr, "[coop video] " __VA_ARGS__); } while (0)

/* ---- small things ------------------------------------------------------------------------ */
uint64_t cv_now_us(void) { return coop_mono_ns() / 1000u; }

static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t* p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t* p) { return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16); }

static int env_int(const char* name, int def)
{
    const char* e = getenv(name);
    return e && *e ? atoi(e) : def;
}

static uint32_t s_rng = 0x9E3779B9u;
static uint32_t rnd32(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_rng; }

/* ---- the pairing key (cv_set_key) --------------------------------------------------------- */
static uint8_t      s_vkey[CAUTH_KEY];
static volatile int s_vkey_on;

void cv_set_key(const uint8_t* key32)
{
    if (key32) { cauth_subkey(key32, "video", s_vkey); s_vkey_on = 1; }
    else s_vkey_on = 0;
}

/* p[0..n) sealed: the MAC goes at p + n (room for CAUTH_MAC more). Returns the new size. */
static size_t seal(uint8_t* p, size_t n)
{
    if (!s_vkey_on) return n;
    cauth_hmac2(s_vkey, CAUTH_KEY, p, n, NULL, 0, p + n, CAUTH_MAC);
    return n + CAUTH_MAC;
}
/* the size without its MAC, or -1 when the MAC is wrong (or missing) */
static long unseal(const uint8_t* p, long n)
{
    if (!s_vkey_on) return n;
    if (n < 4 + CAUTH_MAC) return -1;
    uint8_t mac[CAUTH_MAC];
    cauth_hmac2(s_vkey, CAUTH_KEY, p, (size_t)(n - CAUTH_MAC), NULL, 0, mac, sizeof mac);
    return cauth_equal(mac, p + n - CAUTH_MAC, CAUTH_MAC) ? n - CAUTH_MAC : -1;
}

#define CV_MAX_FRAME   (2u << 20)                                    /* one access unit, bytes */
#define CV_MAX_FRAGS   ((CV_MAX_FRAME + CV_PAYLOAD - 1) / CV_PAYLOAD)
#define CV_STORE       8u                                            /* host: frames kept for NACKs */
#define CV_SLOTS       8u                                            /* client: frames assembling */
#define CV_QUEUE       16u                                           /* client: frames to decode */

/* ---- sockets (dual-stack where the host allows it) ---------------------------------------- */
typedef struct { struct sockaddr_storage ss; socklen_t len; } cv_addr;

static int sock_nonblock(coop_sock_t s)
{
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on);
#else
    const int f = fcntl(s, F_GETFL, 0);
    return f < 0 ? -1 : fcntl(s, F_SETFL, f | O_NONBLOCK);
#endif
}

/* bound to `port` on every address; *fam = AF_INET6 (accepts IPv4 too) or AF_INET */
CV_MAYBE_UNUSED static coop_sock_t cv_bind(uint16_t port, int* fam)
{
    if (!coop_sock_init()) return COOP_BAD_SOCK;
    coop_sock_t s = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (s != COOP_BAD_SOCK) {
        int off = 0;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&off, (int)sizeof off);
        struct sockaddr_in6 a;
        memset(&a, 0, sizeof a);
        a.sin6_family = AF_INET6;
        a.sin6_addr = in6addr_any;
        a.sin6_port = htons(port);
        if (bind(s, (const struct sockaddr*)&a, (int)sizeof a) == 0) *fam = AF_INET6;
        else { coop_sock_close(s); s = COOP_BAD_SOCK; }
    }
    if (s == COOP_BAD_SOCK) {
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == COOP_BAD_SOCK) return s;
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = htons(port);
        if (bind(s, (const struct sockaddr*)&a, (int)sizeof a) != 0) { coop_sock_close(s); return COOP_BAD_SOCK; }
        *fam = AF_INET;
    }
    int buf = 4 << 20;   /* an IDR burst must not overflow the kernel's queue */
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&buf, (int)sizeof buf);
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char*)&buf, (int)sizeof buf);
    sock_nonblock(s);
    return s;
}

/* "ip", "ip:port", "[v6]", "[v6]:port", "v6", "name[:port]"; for a socket of family `fam` */
CV_MAYBE_UNUSED static int cv_resolve(const char* str, uint16_t defport, int fam, cv_addr* out)
{
    char host[256], port[16];
    if (!str || !*str) return -1;
    snprintf(port, sizeof port, "%u", (unsigned)defport);
    const char* colon = strrchr(str, ':');
    if (str[0] == '[') {
        const char* end = strchr(str, ']');
        if (!end || (size_t)(end - str - 1) >= sizeof host) return -1;
        memcpy(host, str + 1, (size_t)(end - str - 1));
        host[end - str - 1] = 0;
        if (end[1] == ':') snprintf(port, sizeof port, "%s", end + 2);
    } else if (colon && strchr(str, ':') == colon) {          /* one colon: host:port */
        if ((size_t)(colon - str) >= sizeof host) return -1;
        memcpy(host, str, (size_t)(colon - str));
        host[colon - str] = 0;
        snprintf(port, sizeof port, "%s", colon + 1);
    } else {
        snprintf(host, sizeof host, "%s", str);                /* name, IPv4 or bare IPv6 */
    }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = fam == AF_INET ? AF_INET : AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return -1;
    memset(out, 0, sizeof *out);
    if (fam == AF_INET6 && res->ai_family == AF_INET) {        /* IPv4 through a dual-stack socket */
        const struct sockaddr_in* v4 = (const struct sockaddr_in*)res->ai_addr;
        struct sockaddr_in6* m = (struct sockaddr_in6*)&out->ss;
        m->sin6_family = AF_INET6;
        m->sin6_port = v4->sin_port;
        uint8_t* b = (uint8_t*)&m->sin6_addr;
        b[10] = b[11] = 0xFF;
        memcpy(b + 12, &v4->sin_addr, 4);
        out->len = (socklen_t)sizeof *m;
    } else {
        memcpy(&out->ss, res->ai_addr, res->ai_addrlen);
        out->len = (socklen_t)res->ai_addrlen;
    }
    freeaddrinfo(res);
    return 0;
}

static void cv_addr_str(const cv_addr* a, char* out, size_t n)
{
    char ip[64] = "?";
    unsigned port = 0;
    if (a->ss.ss_family == AF_INET6) {
        const struct sockaddr_in6* s6 = (const struct sockaddr_in6*)&a->ss;
        const uint8_t* b = (const uint8_t*)&s6->sin6_addr;
        static const uint8_t mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
        if (!memcmp(b, mapped, 12)) snprintf(ip, sizeof ip, "%u.%u.%u.%u", b[12], b[13], b[14], b[15]);
        else inet_ntop(AF_INET6, (const void*)&s6->sin6_addr, ip, sizeof ip);
        port = ntohs(s6->sin6_port);
        if (memcmp(b, mapped, 12)) { snprintf(out, n, "[%s]:%u", ip, port); return; }
    } else if (a->ss.ss_family == AF_INET) {
        const struct sockaddr_in* s4 = (const struct sockaddr_in*)&a->ss;
        inet_ntop(AF_INET, (const void*)&s4->sin_addr, ip, sizeof ip);
        port = ntohs(s4->sin_port);
    }
    snprintf(out, n, "%s:%u", ip, port);
}

static int cv_same_ip(const cv_addr* a, const cv_addr* b)
{
    if (a->ss.ss_family != b->ss.ss_family) return 0;
    if (a->ss.ss_family == AF_INET6)
        return !memcmp(&((const struct sockaddr_in6*)&a->ss)->sin6_addr,
                       &((const struct sockaddr_in6*)&b->ss)->sin6_addr, 16);
    return ((const struct sockaddr_in*)&a->ss)->sin_addr.s_addr ==
           ((const struct sockaddr_in*)&b->ss)->sin_addr.s_addr;
}

static int cv_wait_readable(coop_sock_t s, int ms)
{
    fd_set r;
    FD_ZERO(&r);
    FD_SET(s, &r);
    struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
    return select((int)s + 1, &r, NULL, NULL, &tv) > 0;
}

static long cv_recvfrom(coop_sock_t s, uint8_t* p, size_t n, cv_addr* from)
{
    from->len = (socklen_t)sizeof from->ss;
    return (long)recvfrom(s, (char*)p, (int)n, 0, (struct sockaddr*)&from->ss, &from->len);
}

/* ---- statistics, per 1 s window (and 5 s for loss) ---------------------------------------- */
typedef struct {
    pthread_mutex_t mu;
    uint64_t win_us;
    uint64_t bytes, frames;
    double   work_ms;                 /* encode or decode time, this window */
    uint32_t kbps;
    float    fps, work_avg;
    /* loss: 5 one-second buckets of (expected, received) datagrams */
    uint32_t exp[5], got[5];
    int      bucket;
    float    loss_pct;
    int      latency_ms;
    uint32_t frames_total, frames_lost, keyframes, nacks, resent, fec, stale;
} cv_counters;

static void ctr_tick(cv_counters* c, uint64_t now)
{
    if (!c->win_us) c->win_us = now;
    if (now - c->win_us < 1000000u) return;
    const double s = (double)(now - c->win_us) / 1e6;
    c->kbps = (uint32_t)((double)c->bytes * 8.0 / 1000.0 / s);
    c->fps = (float)((double)c->frames / s);
    c->work_avg = c->frames ? (float)(c->work_ms / (double)c->frames) : 0.0f;
    uint32_t e = 0, g = 0;
    for (int i = 0; i < 5; i++) { e += c->exp[i]; g += c->got[i]; }
    if (e) c->loss_pct = g >= e ? 0.0f : 100.0f * (float)(e - g) / (float)e;
    c->bucket = (c->bucket + 1) % 5;
    c->exp[c->bucket] = c->got[c->bucket] = 0;
    c->bytes = c->frames = 0;
    c->work_ms = 0;
    c->win_us = now;
}

/* ---- the adaptive rate (coop_video.h) ------------------------------------------------------ */
#define ABR_WINDOW_US      250000u    /* a decision looks at this much feedback (or 30 datagrams) */
#define ABR_DEC_GAP_US     300000u    /* between two cuts: the last one must reach the queue */
#define ABR_INC_GAP_US     1000000u   /* one step up a second ... */
#define ABR_HOLD_US        4000000u   /* ... and none for this long after a cut */
#define ABR_HOLD_SEVERE_US 6000000u

void cv_abr_init(cv_abr* a, int max_kbps, uint64_t now_us)
{
    memset(a, 0, sizeof *a);
    a->max_kbps = max_kbps > 0 ? max_kbps : 8000;
    a->min_kbps = a->max_kbps / 8 > 500 ? a->max_kbps / 8 : 500;
    if (a->min_kbps > a->max_kbps) a->min_kbps = a->max_kbps;
    a->kbps = a->max_kbps;
    a->t_win = a->t_inc = now_us;
    a->rtt_ms = a->rtt_min_ms = -1;
    a->queue_ms = -1;
    snprintf(a->why, sizeof a->why, "start");
}

int cv_abr_update(cv_abr* a, const cv_abr_fb* fb, uint64_t now_us)
{
    if (fb) {
        a->w_exp += fb->expected;
        a->w_got += fb->received < fb->expected ? fb->received : fb->expected;
        a->w_bytes += fb->bytes;
        a->w_us += fb->interval_us;
        if (fb->queue_ms > a->w_queue) a->w_queue = fb->queue_ms;
        a->w_missing |= fb->missing;
        if (fb->rtt_ms >= 0) {
            a->rtt_ms = fb->rtt_ms;
            /* the floor follows a path that got slower for good, after 10 s */
            if (a->rtt_min_ms < 0 || fb->rtt_ms < a->rtt_min_ms || now_us - a->t_rtt_min > 10000000u) {
                a->rtt_min_ms = fb->rtt_ms;
                a->t_rtt_min = now_us;
            }
        }
    }
    const int severe_now = a->w_missing || a->w_queue > 100;
    if (!severe_now && now_us - a->t_win < ABR_WINDOW_US) return 0;
    if (!severe_now && a->w_exp < 30 && now_us - a->t_win < 4 * ABR_WINDOW_US) return 0;
    const float loss = a->w_exp ? (float)(a->w_exp - a->w_got) / (float)a->w_exp : 0.0f;
    const int recv = a->w_us ? (int)((uint64_t)a->w_bytes * 8000u / a->w_us) : 0;
    const int queue = a->w_queue;
    const int rtt_up = a->rtt_ms >= 0 && a->rtt_min_ms >= 0 ? a->rtt_ms - a->rtt_min_ms : 0;
    const int missing = a->w_missing;
    a->loss = loss; a->queue_ms = queue; a->recv_kbps = recv;
    a->w_exp = a->w_got = a->w_bytes = a->w_us = 0;
    a->w_queue = 0; a->w_missing = 0;
    a->t_win = now_us;

    int k = a->kbps;
    const int severe = missing || loss > 0.15f || queue > 100 || rtt_up > 150;
    const int over = severe || loss > 0.05f || queue > 40 || rtt_up > 60;
    const int clean = loss < 0.02f && queue < 15 && rtt_up < 30;
    if (over) {
        if (now_us - a->t_dec < ABR_DEC_GAP_US + (uint64_t)(a->rtt_ms > 0 ? a->rtt_ms : 0) * 1000u) return 0;
        /* what got through bounds the next rate (the datagrams carry FEC and headers: ~15%) */
        /* cuts less than 3 s apart are one episode */
        if (!a->t_episode || now_us - a->t_episode > 3000000u) a->episode_kbps = a->kbps;
        a->t_episode = now_us;
        if (severe) {
            k = k * 7 / 10;
            if (recv > 0 && !missing && recv * 8 / 10 < k) k = recv * 8 / 10;
        } else {
            k = k * 87 / 100;
            if (recv > 0 && queue > 40 && recv * 85 / 100 < k) k = recv * 85 / 100;
        }
        /* loss with no queue behind it (a Wi-Fi burst, not a full link) is not cured by a lower
         * rate: half of where the episode started is as low as it goes */
        if (!missing && queue <= 40 && rtt_up <= 60 && k < a->episode_kbps / 2) k = a->episode_kbps / 2;
        if (k < a->min_kbps) k = a->min_kbps;
        a->t_dec = now_us;
        a->hold_until = now_us + (severe ? ABR_HOLD_SEVERE_US : ABR_HOLD_US);
        if (k != a->kbps) {
            snprintf(a->why, sizeof a->why, "%s loss %.0f%% queue %d ms%s", severe ? "cut" : "down",
                     (double)(loss * 100.0f), queue, missing ? " no reports" : "");
            a->decreases++;
        }
    } else if (clean && now_us >= a->hold_until && now_us - a->t_inc >= ABR_INC_GAP_US && k < a->max_kbps) {
        const int step = k * 6 / 100 > 100 ? k * 6 / 100 : 100;
        k = k + step > a->max_kbps ? a->max_kbps : k + step;
        a->t_inc = now_us;
        snprintf(a->why, sizeof a->why, "up (clean path)");
        a->increases++;
    }
    if (k == a->kbps) return 0;
    a->kbps = k;
    return 1;
}

/* ---- colour conversion (BT.601, limited range) --------------------------------------------- */
static inline uint8_t clamp8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

/* RGBA -> Y plane + chroma (I420: u/v planes, step 1; NV12: u = uv, v = uv + 1, step 2) */
CV_MAYBE_UNUSED static void rgba_to_yuv420(const uint8_t* src, int stride, int w, int h,
                           uint8_t* y, int ys, uint8_t* u, uint8_t* v, int cs, int step)
{
    for (int j = 0; j < h; j += 2) {
        const uint8_t* r0 = src + (size_t)j * stride;
        const uint8_t* r1 = j + 1 < h ? r0 + stride : r0;
        uint8_t* y0 = y + (size_t)j * ys;
        uint8_t* y1 = j + 1 < h ? y0 + ys : y0;
        uint8_t* uu = u + (size_t)(j / 2) * cs;
        uint8_t* vv = v + (size_t)(j / 2) * cs;
        for (int i = 0; i < w; i += 2) {
            const int i1 = i + 1 < w ? i + 1 : i;
            const uint8_t* p[4] = { r0 + i * 4, r0 + i1 * 4, r1 + i * 4, r1 + i1 * 4 };
            int sr = 0, sg = 0, sb = 0;
            for (int k = 0; k < 4; k++) {
                const int R = p[k][0], G = p[k][1], B = p[k][2];
                const uint8_t Y = (uint8_t)(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16);
                if (k == 0) y0[i] = Y; else if (k == 1) y0[i1] = Y; else if (k == 2) y1[i] = Y; else y1[i1] = Y;
                sr += R; sg += G; sb += B;
            }
            sr = (sr + 2) >> 2; sg = (sg + 2) >> 2; sb = (sb + 2) >> 2;
            uu[(i / 2) * step] = clamp8(((-38 * sr - 74 * sg + 112 * sb + 128) >> 8) + 128);
            vv[(i / 2) * step] = clamp8(((112 * sr - 94 * sg - 18 * sb + 128) >> 8) + 128);
        }
    }
}

CV_MAYBE_UNUSED static void yuv420_to_rgba(const uint8_t* y, int ys, const uint8_t* u, const uint8_t* v, int cs, int step,
                           int w, int h, int full, uint8_t* dst, int ds)
{
    for (int j = 0; j < h; j++) {
        const uint8_t* yr = y + (size_t)j * ys;
        const uint8_t* ur = u + (size_t)(j / 2) * cs;
        const uint8_t* vr = v + (size_t)(j / 2) * cs;
        uint8_t* o = dst + (size_t)j * ds;
        for (int i = 0; i < w; i++) {
            const int D = ur[(i / 2) * step] - 128, E = vr[(i / 2) * step] - 128;
            int r, g, b;
            if (full) {
                const int C = yr[i] << 8;
                r = (C + 359 * E + 128) >> 8;
                g = (C - 88 * D - 183 * E + 128) >> 8;
                b = (C + 454 * D + 128) >> 8;
            } else {
                const int C = 298 * (yr[i] - 16);
                r = (C + 409 * E + 128) >> 8;
                g = (C - 100 * D - 208 * E + 128) >> 8;
                b = (C + 516 * D + 128) >> 8;
            }
            o[i * 4 + 0] = clamp8(r); o[i * 4 + 1] = clamp8(g); o[i * 4 + 2] = clamp8(b); o[i * 4 + 3] = 255;
        }
    }
}

/* ======================================== encoder ========================================== */
#ifdef COOP_HAVE_FFMPEG
typedef struct {
    const AVCodec*  codec;
    AVCodecContext* ctx;
    AVBufferRef*    hwdev;
    AVBufferRef*    hwframes;
    AVFrame*        sw;
    AVFrame*        hw;
    AVPacket*       pkt;
    enum AVPixelFormat sw_fmt;
    int             w, h, fps, kbps;
    int             dyn;              /* the rate changes on a live encoder (no reopen, no IDR) */
    int64_t         last_pts;
    char            name[32];
} cv_enc;

/* CBR with two frames of VBV: low delay, and an IDR can only be ~2 frames' worth */
static void enc_rate_fields(AVCodecContext* x, int fps, int kbps)
{
    x->bit_rate = (int64_t)kbps * 1000;
    x->rc_max_rate = x->bit_rate;
    x->rc_buffer_size = (int)(x->bit_rate * 2 / fps);
}

static void enc_close(cv_enc* e)
{
    if (e->ctx) avcodec_free_context(&e->ctx);
    av_buffer_unref(&e->hwframes);
    av_buffer_unref(&e->hwdev);
    av_frame_free(&e->sw);
    av_frame_free(&e->hw);
    av_packet_free(&e->pkt);
    memset(e, 0, sizeof *e);
}

static enum AVPixelFormat enc_pick_fmt(const AVCodec* c)
{
    const enum AVPixelFormat* f = NULL;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void* cfg = NULL;
    int n = 0;
    if (avcodec_get_supported_config(NULL, c, AV_CODEC_CONFIG_PIX_FORMAT, 0, &cfg, &n) >= 0 && cfg)
        f = (const enum AVPixelFormat*)cfg;
#else
    f = c->pix_fmts;
#endif
    if (!f) return AV_PIX_FMT_YUV420P;
    for (const enum AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; p++) if (*p == AV_PIX_FMT_NV12) return *p;
    for (const enum AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; p++) if (*p == AV_PIX_FMT_YUV420P) return *p;
    return AV_PIX_FMT_NONE;
}

/* keep_dev: a VAAPI device to reuse (ownership passes in; NULL opens one). slices: H.264 slices
 * per picture for the hardware encoders that take avctx->slices (0: the encoder's own, one). */
static int enc_open_one_s(cv_enc* e, const char* name, int w, int h, int fps, int kbps, AVBufferRef* keep_dev,
                          int slices)
{
    memset(e, 0, sizeof *e);
    e->hwdev = keep_dev;
    const AVCodec* c = avcodec_find_encoder_by_name(name);
    if (!c) { av_buffer_unref(&e->hwdev); return -1; }
    const int vaapi = !strcmp(name, "h264_vaapi");
    AVCodecContext* x = avcodec_alloc_context3(c);
    if (!x) { av_buffer_unref(&e->hwdev); return -1; }
    e->codec = c;
    e->ctx = x;
    snprintf(e->name, sizeof e->name, "%s", name);
    x->width = w;
    x->height = h;
    x->time_base = (AVRational){ 1, 1000000 };
    x->framerate = (AVRational){ fps, 1 };
    enc_rate_fields(x, fps, kbps);
    x->gop_size = fps * env_int("PS3RECOMP_COOP_VGOP_S", 10);   /* IDRs come on request; this is a floor */
    x->max_b_frames = 0;
    x->refs = 1;
    x->flags |= AV_CODEC_FLAG_LOW_DELAY;
    x->color_range = AVCOL_RANGE_MPEG;
    x->colorspace = AVCOL_SPC_SMPTE170M;
    x->color_primaries = AVCOL_PRI_SMPTE170M;
    x->color_trc = AVCOL_TRC_SMPTE170M;
    AVDictionary* o = NULL;
    if (!strcmp(name, "libx264")) {
        x->thread_count = 4;
        av_dict_set(&o, "preset", "ultrafast", 0);
        av_dict_set(&o, "tune", "zerolatency", 0);
        /* slices of about a datagram: one lost datagram costs one slice, not a frame's worth */
        av_dict_set(&o, "x264-params", "slice-max-size=1100:scenecut=0", 0);
    } else if (vaapi) {
        av_dict_set(&o, "rc_mode", "CBR", 0);
        av_dict_set(&o, "async_depth", "1", 0);
        /* One slice per picture leaves the friend's software decoder on one thread (FFmpeg's
         * h264 threads by slice here; frame threads would hold frames back): 1080p took
         * 5.9 ms a frame with 1 slice, 2.4 ms with 4 (docs/coop/PERF_COOP.md). */
        if (slices > 1) x->slices = slices;
    } else if (!strcmp(name, "h264_nvenc")) {
        av_dict_set(&o, "preset", "p1", 0);
        av_dict_set(&o, "tune", "ull", 0);
        av_dict_set(&o, "rc", "cbr", 0);
        av_dict_set(&o, "zerolatency", "1", 0);
        av_dict_set(&o, "delay", "0", 0);
        av_dict_set(&o, "forced-idr", "1", 0);
    } else if (!strcmp(name, "h264_amf")) {
        av_dict_set(&o, "usage", "ultralowlatency", 0);
        av_dict_set(&o, "rc", "cbr", 0);
        av_dict_set(&o, "quality", "speed", 0);
    } else if (!strcmp(name, "h264_qsv")) {
        av_dict_set(&o, "preset", "veryfast", 0);
        av_dict_set(&o, "async_depth", "1", 0);
        av_dict_set(&o, "forced_idr", "1", 0);
        av_dict_set(&o, "look_ahead", "0", 0);
    } else if (!strcmp(name, "h264_videotoolbox")) {
        av_dict_set(&o, "realtime", "1", 0);
        av_dict_set(&o, "prio_speed", "1", 0);
    } else if (!strcmp(name, "h264_mf")) {
        av_dict_set(&o, "rate_control", "cbr", 0);
        av_dict_set(&o, "scenario", "display_remoting", 0);
        av_dict_set(&o, "hw_encoding", "1", 0);
    }
    if (vaapi) {
        const char* dev = getenv("PS3RECOMP_COOP_VAAPI_DEVICE");     /* e.g. /dev/dri/renderD128 */
        if (!e->hwdev && av_hwdevice_ctx_create(&e->hwdev, AV_HWDEVICE_TYPE_VAAPI, dev, NULL, 0) < 0) goto fail;
        e->hwframes = av_hwframe_ctx_alloc(e->hwdev);
        if (!e->hwframes) goto fail;
        AVHWFramesContext* fc = (AVHWFramesContext*)e->hwframes->data;
        fc->format = AV_PIX_FMT_VAAPI;
        fc->sw_format = AV_PIX_FMT_NV12;
        fc->width = w;
        fc->height = h;
        fc->initial_pool_size = 4;
        if (av_hwframe_ctx_init(e->hwframes) < 0) goto fail;
        x->pix_fmt = AV_PIX_FMT_VAAPI;
        x->hw_frames_ctx = av_buffer_ref(e->hwframes);
        e->sw_fmt = AV_PIX_FMT_NV12;
    } else {
        e->sw_fmt = enc_pick_fmt(c);
        if (e->sw_fmt == AV_PIX_FMT_NONE) goto fail;
        x->pix_fmt = e->sw_fmt;
    }
    if (avcodec_open2(x, c, &o) < 0) goto fail;
    av_dict_free(&o);
    e->sw = av_frame_alloc();
    e->pkt = av_packet_alloc();
    if (!e->sw || !e->pkt) { enc_close(e); return -1; }
    e->sw->format = e->sw_fmt;
    e->sw->width = w;
    e->sw->height = h;
    if (av_frame_get_buffer(e->sw, 32) < 0) { enc_close(e); return -1; }
    if (vaapi && !(e->hw = av_frame_alloc())) { enc_close(e); return -1; }
    e->w = w;
    e->h = h;
    e->fps = fps;
    e->kbps = kbps;
    /* FFmpeg's wrappers that pick up a new bit_rate on the next frame (libx264: x264_encoder_
     * reconfig; nvenc: dynamic bitrate; qsv: a reset); the others get a new encoder */
    e->dyn = !strcmp(name, "libx264") || !strcmp(name, "h264_nvenc") || !strcmp(name, "h264_qsv");
    e->last_pts = -1;
    return 0;
fail:
    av_dict_free(&o);
    enc_close(e);
    return -1;
}

/* PS3RECOMP_COOP_VSLICES (default 4; 0/1: one): slices per picture for h264_vaapi. A driver
 * that refuses them gets one slice, and that is remembered for the reopens. */
static int s_enc_slices = -1;
static int enc_open_one(cv_enc* e, const char* name, int w, int h, int fps, int kbps, AVBufferRef* keep_dev)
{
    if (s_enc_slices < 0) {
        s_enc_slices = env_int("PS3RECOMP_COOP_VSLICES", 4);
        if (s_enc_slices < 1) s_enc_slices = 1;
        if (s_enc_slices > 16) s_enc_slices = 16;
    }
    if (strcmp(name, "h264_vaapi") || s_enc_slices <= 1) return enc_open_one_s(e, name, w, h, fps, kbps, keep_dev, 0);
    AVBufferRef* again = keep_dev ? av_buffer_ref(keep_dev) : NULL;
    if (!enc_open_one_s(e, name, w, h, fps, kbps, keep_dev, s_enc_slices)) {
        av_buffer_unref(&again);
        return 0;
    }
    if (enc_open_one_s(e, name, w, h, fps, kbps, again, 0)) return -1;   /* no VAAPI at all */
    CV_LOG("%s did not open with %d slices: one slice\n", name, s_enc_slices);
    s_enc_slices = 1;
    return 0;
}

static int enc_open(cv_enc* e, int w, int h, int fps, int kbps)
{
    static const char* const order[] = {
#if defined(__APPLE__)
        "h264_videotoolbox",
#elif defined(_WIN32)
        "h264_nvenc", "h264_amf", "h264_qsv", "h264_mf",
#else
        "h264_vaapi", "h264_nvenc", "h264_qsv",
#endif
        "libx264", "libopenh264", NULL,
    };
    const char* want = getenv("PS3RECOMP_COOP_VENC");
    if (want && *want) {
        if (!enc_open_one(e, want, w, h, fps, kbps, NULL)) return 0;
        CV_LOG("PS3RECOMP_COOP_VENC=%s did not open: the usual order\n", want);
    }
    for (int i = 0; order[i]; i++) {
        if (want && !strcmp(want, order[i])) continue;
        if (!enc_open_one(e, order[i], w, h, fps, kbps, NULL)) return 0;
    }
    return -1;
}

/* A new rate: live where the encoder takes it (0), else the same encoder opened again at that
 * rate, keeping the VAAPI device (1: the next frame is an IDR), -1 when that failed (closed). */
static int enc_set_rate(cv_enc* e, int kbps)
{
    if (e->dyn) {
        enc_rate_fields(e->ctx, e->fps, kbps);
        e->kbps = kbps;
        return 0;
    }
    char name[32];
    snprintf(name, sizeof name, "%s", e->name);
    const int w = e->w, h = e->h, fps = e->fps;
    const int64_t last = e->last_pts;
    AVBufferRef* dev = e->hwdev ? av_buffer_ref(e->hwdev) : NULL;
    enc_close(e);
    if (enc_open_one(e, name, w, h, fps, kbps, dev)) return -1;
    e->last_pts = last;
    return 1;
}

typedef void (*cv_au_fn)(const uint8_t* data, int size, int key);

/* where the last enc_frame's time went (the encoder thread's own): colour conversion, the
 * upload into the hardware frame, the encoder itself, the datagrams out (paced) */
static struct { uint64_t conv_us, up_us, enc_us, send_us; } s_enc_t;

/* one frame in; every access unit that comes out goes to `out` */
static int enc_frame(cv_enc* e, const uint8_t* rgba, int stride, int64_t pts_us, int idr, cv_au_fn out)
{
    const uint64_t t0 = cv_now_us();
    if (av_frame_make_writable(e->sw) < 0) return -1;
    AVFrame* s = e->sw;
    if (e->sw_fmt == AV_PIX_FMT_NV12)
        rgba_to_yuv420(rgba, stride, e->w, e->h, s->data[0], s->linesize[0], s->data[1], s->data[1] + 1,
                       s->linesize[1], 2);
    else
        rgba_to_yuv420(rgba, stride, e->w, e->h, s->data[0], s->linesize[0], s->data[1], s->data[2],
                       s->linesize[1], 1);
    AVFrame* in = s;
    const uint64_t t1 = cv_now_us();
    if (e->hw) {
        av_frame_unref(e->hw);
        if (av_hwframe_get_buffer(e->hwframes, e->hw, 0) < 0 || av_hwframe_transfer_data(e->hw, s, 0) < 0)
            return -1;
        in = e->hw;
    }
    const uint64_t t2 = cv_now_us();
    if (pts_us <= e->last_pts) pts_us = e->last_pts + 1;
    e->last_pts = pts_us;
    in->pts = pts_us;
    in->pict_type = idr ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
#ifdef AV_FRAME_FLAG_KEY
    if (idr) in->flags |= AV_FRAME_FLAG_KEY;
    else in->flags &= ~AV_FRAME_FLAG_KEY;
#endif
    int r = avcodec_send_frame(e->ctx, in);
    if (r < 0) return -1;
    uint64_t send_us = 0;
    while ((r = avcodec_receive_packet(e->ctx, e->pkt)) == 0) {
        const uint64_t ts = cv_now_us();
        out(e->pkt->data, e->pkt->size, (e->pkt->flags & AV_PKT_FLAG_KEY) != 0);
        send_us += cv_now_us() - ts;
        av_packet_unref(e->pkt);
    }
    s_enc_t.conv_us = t1 - t0;
    s_enc_t.up_us = t2 - t1;
    s_enc_t.enc_us = cv_now_us() - t2 - send_us;
    s_enc_t.send_us = send_us;
    return r == AVERROR(EAGAIN) || r == AVERROR_EOF ? 0 : -1;
}
#endif /* COOP_HAVE_FFMPEG */

/* ========================================== host =========================================== */
static struct {
    pthread_mutex_t mu;               /* the capture buffer and `open` */
    pthread_cond_t  cv;
    int             open;             /* cv_host_start .. cv_host_stop */
    uint8_t*        buf[2];           /* [0] filled by the renderer, [1] the encoder's */
    size_t          cap[2];
    int             w, h;
    uint64_t        pts;
    int             pending;
    uint32_t        overwritten;      /* frames the encoder never saw (it was busy) */
    uint64_t        copy_n, copy_us, copy_worst;   /* cv_host_submit_rgba's copy, on the caller's thread */
} s_in = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

typedef struct {
    uint32_t id, bytes, pts;
    uint8_t  flags, group;
    uint16_t ndata;
    uint8_t* data;
    size_t   cap;
} cv_sent;

static struct {
    coop_sock_t     sock;
    int             fam;
    cv_addr         peer;
    pthread_mutex_t peer_mu;
    pthread_t       th_enc, th_rx;
    int             th_enc_on, th_rx_on;
    volatile int    stop;
    volatile int    idr;              /* next frame is an IDR */
    int             w, h, fps, kbps, fec, pace;
    uint16_t        local_port;
    int             mode;             /* rsx_capture mode */
    uint32_t        next_id;
    pthread_mutex_t store_mu;
    cv_sent         store[CV_STORE];
    cv_counters     st;
    char            codec[32];
    int             remote_lat_ms;
    /* the adaptive rate: the controller lives on the receive thread (under st.mu), the encoder
     * thread follows target_kbps */
    cv_abr          abr;
    volatile int    target_kbps;
    uint64_t        last_report_us, t_missing;
    int             have_report, rtt_ms;
    uint32_t        reopens;
    /* keyframe pacing: requests become idr_pending; the encoder grants one at most every
     * idr_gap_us (200 ms, doubling up to 2 s while they keep coming); a request for a frame an
     * IDR already on its way covers is dropped */
    volatile int    idr_pending;
    volatile int    idr_held;         /* the pending one is waiting out the gap (counted once) */
    volatile uint64_t last_idr_us;
    volatile uint32_t last_idr_id;
    volatile int    have_idr;
    uint32_t        idr_gap_us;
    uint32_t        idr_deferred;
    volatile int    aux_ok;           /* the socket is up for cv_host_send_aux */
    uint32_t        foreign;          /* datagrams from another IP, or without the seal */
} s_vhost = { .sock = COOP_BAD_SOCK, .peer_mu = PTHREAD_MUTEX_INITIALIZER,
             .store_mu = PTHREAD_MUTEX_INITIALIZER, .st = { .mu = PTHREAD_MUTEX_INITIALIZER },
             .remote_lat_ms = -1, .rtt_ms = -1, .idr_gap_us = 200000u };

#define IDR_GAP_MIN_US 200000u
#define IDR_GAP_MAX_US 2000000u

static float s_test_loss;
void cv_test_set_send_loss(float f) { s_test_loss = f < 0 ? 0 : f > 1 ? 1 : f; }

static void host_sendto_now(const uint8_t* p, size_t n)
{
    pthread_mutex_lock(&s_vhost.peer_mu);
    const cv_addr to = s_vhost.peer;
    pthread_mutex_unlock(&s_vhost.peer_mu);
    sendto(s_vhost.sock, (const char*)p, (int)n, 0, (const struct sockaddr*)&to.ss, (int)to.len);
}

/* ---- tests: an emulated bottleneck between the host and the socket -------------------------
 * cap_kbps through a drop-tail queue queue_ms deep, plus 1 ms; a thread sends each datagram at
 * the time it would leave the bottleneck. */
#define LINK_RING 8192u
typedef struct { uint64_t at; uint16_t n; uint8_t d[CV_DGRAM]; } cv_link_pkt;
static struct {
    pthread_mutex_t mu;
    pthread_t       th;
    int             run;
    volatile int    on;
    double          bytes_per_us;
    uint64_t        queue_us, free_at;
    cv_link_pkt*    q;
    unsigned        h, t;
    uint32_t        drops;
} s_link = { .mu = PTHREAD_MUTEX_INITIALIZER };

static void* link_main(void* arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&s_link.mu);
        const int quit = !s_link.on && s_link.h == s_link.t;
        int have = 0;
        cv_link_pkt pk;
        if (s_link.h != s_link.t && s_link.q[s_link.h % LINK_RING].at <= cv_now_us()) {
            pk = s_link.q[s_link.h % LINK_RING];
            s_link.h++;
            have = 1;
        }
        pthread_mutex_unlock(&s_link.mu);
        if (quit) break;
        if (have) { if (s_vhost.sock != COOP_BAD_SOCK) host_sendto_now(pk.d, pk.n); }
        else coop_sleep_us(100);
    }
    return NULL;
}

static void link_stop(void)
{
    pthread_mutex_lock(&s_link.mu);
    s_link.on = 0;
    const int run = s_link.run;
    s_link.run = 0;
    pthread_mutex_unlock(&s_link.mu);
    if (run) pthread_join(s_link.th, NULL);
    pthread_mutex_lock(&s_link.mu);
    free(s_link.q);
    s_link.q = NULL;
    s_link.h = s_link.t = 0;
    pthread_mutex_unlock(&s_link.mu);
}

void cv_test_set_link(int cap_kbps, int queue_ms)
{
    if (cap_kbps <= 0) { link_stop(); return; }
    pthread_mutex_lock(&s_link.mu);
    if (!s_link.q) s_link.q = (cv_link_pkt*)calloc(LINK_RING, sizeof *s_link.q);
    s_link.bytes_per_us = (double)cap_kbps / 8000.0;
    s_link.queue_us = (uint64_t)(queue_ms > 0 ? queue_ms : 1) * 1000u;
    s_link.on = s_link.q != NULL;
    const int start = s_link.on && !s_link.run;
    if (start) s_link.run = 1;
    pthread_mutex_unlock(&s_link.mu);
    if (start && pthread_create(&s_link.th, NULL, link_main, NULL) != 0) {
        pthread_mutex_lock(&s_link.mu); s_link.run = 0; s_link.on = 0; pthread_mutex_unlock(&s_link.mu);
    }
}

uint32_t cv_test_link_drops(void) { return s_link.drops; }

static void link_push(const uint8_t* p, size_t n)
{
    const uint64_t now = cv_now_us();
    pthread_mutex_lock(&s_link.mu);
    const uint64_t start = s_link.free_at > now ? s_link.free_at : now;
    if (start - now > s_link.queue_us || s_link.t - s_link.h >= LINK_RING) {
        s_link.drops++;
    } else {
        s_link.free_at = start + (uint64_t)((double)(n + 28) / s_link.bytes_per_us);
        cv_link_pkt* k = &s_link.q[s_link.t % LINK_RING];
        k->at = s_link.free_at + 1000u;
        k->n = (uint16_t)n;
        memcpy(k->d, p, n);
        s_link.t++;
    }
    pthread_mutex_unlock(&s_link.mu);
}

static void host_sendto(const uint8_t* p, size_t n)
{
    if (s_test_loss > 0 && (float)(rnd32() % 1000000u) < s_test_loss * 1e6f) return;
    pthread_mutex_lock(&s_vhost.st.mu);
    s_vhost.st.bytes += n + 28;    /* + IP/UDP headers */
    pthread_mutex_unlock(&s_vhost.st.mu);
    if (s_link.on) { link_push(p, n); return; }
    host_sendto_now(p, n);
}

int cv_host_send_aux(const uint8_t* p, size_t n)
{
    if (!s_vhost.aux_ok || !p || n < 4 || n > CV_DGRAM) return -1;
    host_sendto(p, n);
    return 0;
}

static size_t frag_build(uint8_t* p, uint8_t type, const cv_sent* f, uint16_t idx, uint8_t extra_flags)
{
    put16(p, CV_MAGIC);
    p[2] = type;
    p[3] = (uint8_t)(f->flags | extra_flags);
    put32(p + 4, f->id);
    put16(p + 8, idx);
    put16(p + 10, f->ndata);
    put32(p + 12, f->bytes);
    put32(p + 16, f->pts);
    p[20] = f->group;
    /* when it leaves, after the capture time, in 10 us: the client's one-way delay */
    uint32_t off = ((uint32_t)cv_now_us() - f->pts) / 10u;
    if (off > 0xFFFFFFu) off = 0xFFFFFFu;
    p[21] = (uint8_t)off; p[22] = (uint8_t)(off >> 8); p[23] = (uint8_t)(off >> 16);
    if (type == CV_T_VIDEO) {
        const size_t off = (size_t)idx * CV_PAYLOAD;
        const size_t n = f->bytes - off < CV_PAYLOAD ? f->bytes - off : CV_PAYLOAD;
        memcpy(p + CV_HDR, f->data + off, n);
        return CV_HDR + n;
    }
    /* parity of group idx: XOR of its data fragments, each zero-padded to the payload size */
    memset(p + CV_HDR, 0, CV_PAYLOAD);
    const uint32_t a = (uint32_t)idx * f->group, b = a + f->group < f->ndata ? a + f->group : f->ndata;
    for (uint32_t k = a; k < b; k++) {
        const size_t off = (size_t)k * CV_PAYLOAD;
        const size_t n = f->bytes - off < CV_PAYLOAD ? f->bytes - off : CV_PAYLOAD;
        const uint8_t* d = f->data + off;
        for (size_t i = 0; i < n; i++) p[CV_HDR + i] ^= d[i];
    }
    return CV_HDR + CV_PAYLOAD;
}

static uint32_t s_cur_pts;   /* the capture time of the frame being encoded (encoder thread) */

/* encoder thread: one access unit -> datagrams */
CV_MAYBE_UNUSED static void host_send_au(const uint8_t* data, int size, int key)
{
    if (size <= 0) return;
    if ((uint32_t)size > CV_MAX_FRAME) {
        CV_LOG("access unit of %d bytes over the %u cap: dropped, IDR next\n", size, CV_MAX_FRAME);
        s_vhost.idr = 1;
        return;
    }
    pthread_mutex_lock(&s_vhost.store_mu);
    cv_sent* f = &s_vhost.store[s_vhost.next_id % CV_STORE];
    if (f->cap < (size_t)size) {
        uint8_t* nb = (uint8_t*)realloc(f->data, (size_t)size);
        if (!nb) { pthread_mutex_unlock(&s_vhost.store_mu); return; }
        f->data = nb;
        f->cap = (size_t)size;
    }
    memcpy(f->data, data, (size_t)size);
    f->id = s_vhost.next_id++;
    f->bytes = (uint32_t)size;
    f->pts = s_cur_pts;
    f->flags = key ? CV_F_KEY : 0;
    f->ndata = (uint16_t)((size + CV_PAYLOAD - 1) / CV_PAYLOAD);
    f->group = (uint8_t)s_vhost.fec;
    const cv_sent snap = *f;          /* data stays put: only this thread rewrites store entries */
    pthread_mutex_unlock(&s_vhost.store_mu);

    uint8_t p[CV_DGRAM];
    const uint16_t ngroups = snap.group ? (uint16_t)((snap.ndata + snap.group - 1) / snap.group) : 0;
    const int total = snap.ndata + ngroups;
    int sent = 0;
    for (uint16_t i = 0; i < snap.ndata; i++) {
        host_sendto(p, frag_build(p, CV_T_VIDEO, &snap, i, 0));
        /* a parity datagram right after its group, so a group completes as early as it can */
        if (snap.group && ((i + 1) % snap.group == 0 || i + 1 == snap.ndata))
            host_sendto(p, frag_build(p, CV_T_PARITY, &snap, (uint16_t)(i / snap.group), 0)), sent++;
        /* an IDR is ~100 datagrams: in bursts of 16, 1 ms apart, so a home router's queue keeps up */
        if (s_vhost.pace && ++sent % 16 == 0 && sent < total) coop_sleep_us(1000);
    }
    pthread_mutex_lock(&s_vhost.st.mu);
    s_vhost.st.frames++;
    s_vhost.st.frames_total++;
    if (key) s_vhost.st.keyframes++;
    pthread_mutex_unlock(&s_vhost.st.mu);
    if (key) {
        /* IDRs close together (a burst of loss asking again and again): wider gaps */
        const uint64_t now = cv_now_us();
        if (s_vhost.have_idr && now - s_vhost.last_idr_us < 1500000u)
            s_vhost.idr_gap_us = s_vhost.idr_gap_us * 2 > IDR_GAP_MAX_US ? IDR_GAP_MAX_US : s_vhost.idr_gap_us * 2;
        else if (!s_vhost.have_idr || now - s_vhost.last_idr_us > 5000000u)
            s_vhost.idr_gap_us = IDR_GAP_MIN_US;
        s_vhost.last_idr_us = now;
        s_vhost.last_idr_id = snap.id;
        s_vhost.have_idr = 1;
    }
}

static void host_resend(uint32_t id, const uint8_t* list, int count)
{
    uint8_t p[CV_DGRAM];
    pthread_mutex_lock(&s_vhost.store_mu);
    cv_sent* f = &s_vhost.store[id % CV_STORE];
    if (f->id != id || !f->data) { pthread_mutex_unlock(&s_vhost.store_mu); return; }
    int n = 0;
    if (count == 0xFFFF) {
        for (uint16_t i = 0; i < f->ndata; i++) { host_sendto(p, frag_build(p, CV_T_VIDEO, f, i, CV_F_RESENT)); n++; }
    } else {
        for (int k = 0; k < count; k++) {
            const uint16_t i = get16(list + 2 * k);
            if (i < f->ndata) { host_sendto(p, frag_build(p, CV_T_VIDEO, f, i, CV_F_RESENT)); n++; }
        }
    }
    pthread_mutex_unlock(&s_vhost.store_mu);
    pthread_mutex_lock(&s_vhost.st.mu);
    s_vhost.st.resent += (uint32_t)n;
    pthread_mutex_unlock(&s_vhost.st.mu);
}

CV_MAYBE_UNUSED static void* host_rx_main(void* arg)
{
    (void)arg;
    uint8_t p[CV_DGRAM + 64];
    const uint64_t t0 = cv_now_us();
    int warned = 0;
    while (!s_vhost.stop) {
        if (!warned && !s_vhost.st.frames_total && cv_now_us() - t0 > 8000000u) {
            warned = 1;
            CV_LOG("host: no frame of P2's view in 8 s -- the renderer has no capture (Vulkan engine path "
                   "only), or the game is not alternating views (PS3RECOMP_COOP_REMOTE=host, or the split)\n");
        }
        { /* the client's reports stopped (after it had sent some): the path back is as bad as the
           * path there, or the stream is not getting through at all -- cut */
          const uint64_t now = cv_now_us();
          if (s_vhost.have_report && now - s_vhost.last_report_us > CV_ABR_SILENT_MS * 1000u &&
              now - s_vhost.t_missing >= 500000u) {
              s_vhost.t_missing = now;
              cv_abr_fb fb;
              memset(&fb, 0, sizeof fb);
              fb.queue_ms = fb.rtt_ms = -1;
              fb.missing = 1;
              pthread_mutex_lock(&s_vhost.st.mu);
              if (cv_abr_update(&s_vhost.abr, &fb, now)) {
                  s_vhost.target_kbps = s_vhost.abr.kbps;
                  CV_LOG("rate %d kbps (%s)\n", s_vhost.abr.kbps, s_vhost.abr.why);
              }
              pthread_mutex_unlock(&s_vhost.st.mu);
          } }
        if (!cv_wait_readable(s_vhost.sock, 50)) continue;
        cv_addr from;
        long n;
        while ((n = cv_recvfrom(s_vhost.sock, p, sizeof p, &from)) >= 8) {
            if (get16(p) != CV_MAGIC) continue;
            /* the friend's IP (the session proved it) and, with a key, the friend's seal: a
             * stranger's KEYREQ would force IDRs, its NACK make the host flood the friend, its
             * REPORT steer the rate */
            pthread_mutex_lock(&s_vhost.peer_mu);
            const int same_ip = cv_same_ip(&from, &s_vhost.peer);
            pthread_mutex_unlock(&s_vhost.peer_mu);
            if (!same_ip) { s_vhost.foreign++; continue; }
            if ((n = unseal(p, n)) < 4) { s_vhost.foreign++; continue; }
            /* the client's address as the host sees it (a NAT may have changed its port) */
            pthread_mutex_lock(&s_vhost.peer_mu);
            if (cv_same_ip(&from, &s_vhost.peer) && memcmp(&from.ss, &s_vhost.peer.ss, from.len)) {
                char a[80], b[80];
                cv_addr_str(&s_vhost.peer, a, sizeof a);
                cv_addr_str(&from, b, sizeof b);
                CV_LOG("client answers from %s (was sending to %s): following it\n", b, a);
                s_vhost.peer = from;
            }
            pthread_mutex_unlock(&s_vhost.peer_mu);
            switch (p[2]) {
            case CV_T_NACK:
                if (n >= 10) {
                    const int c = get16(p + 8);
                    if (c == 0xFFFF) host_resend(get32(p + 4), NULL, c);
                    else host_resend(get32(p + 4), p + 10, c * 2 + 10 <= n ? c : (int)(n - 10) / 2);
                }
                break;
            case CV_T_KEYREQ: {
                /* the client asks again every 100 ms until one arrives: a request for a frame an
                 * IDR already on its way covers is that IDR's echo, not a new need */
                const uint32_t stuck = get32(p + 4);
                const uint64_t now = cv_now_us();
                const uint64_t flight = 150000u + (uint64_t)(s_vhost.rtt_ms > 0 ? s_vhost.rtt_ms : 50) * 2000u;
                if (s_vhost.have_idr && (int32_t)(s_vhost.last_idr_id - stuck) >= 0 && now - s_vhost.last_idr_us < flight)
                    break;
                if (!s_vhost.idr_pending) CV_LOG("client asks for a keyframe (stuck at frame %u)\n", stuck);
                s_vhost.idr_pending = 1;
                break; }
            case CV_T_REPORT:
                if (n >= 24) {
                    const uint64_t now = cv_now_us();
                    pthread_mutex_lock(&s_vhost.st.mu);
                    s_vhost.st.loss_pct = (float)get32(p + 4) / 100.0f;
                    /* capture -> decoded + the way back: now - capture time - the client's hold */
                    const uint32_t now32 = (uint32_t)now;
                    const int32_t age = (int32_t)(now32 - get32(p + 16)) - (int32_t)get32(p + 20);
                    s_vhost.remote_lat_ms = get32(p + 12) && age > 0 && age < 5000000 ? age / 1000 : -1;
                    if (n >= CV_REPORT_BYTES) {
                        cv_abr_fb fb;
                        fb.expected = get32(p + 24);
                        fb.received = get32(p + 28);
                        fb.bytes = get32(p + 32);
                        fb.queue_ms = get16(p + 36);
                        fb.interval_us = (uint32_t)get16(p + 38) * 1000u;
                        fb.missing = 0;
                        /* the newest datagram's send time, echoed: now - then - how long it sat */
                        const int32_t rtt = (int32_t)(now32 - get32(p + 40)) - (int32_t)get32(p + 44);
                        fb.rtt_ms = rtt >= 0 && rtt < 5000000 ? rtt / 1000 : -1;
                        if (fb.rtt_ms >= 0) s_vhost.rtt_ms = s_vhost.rtt_ms < 0 ? fb.rtt_ms : (s_vhost.rtt_ms * 7 + fb.rtt_ms) / 8;
                        s_vhost.last_report_us = now;
                        s_vhost.have_report = 1;
                        if (cv_abr_update(&s_vhost.abr, &fb, now)) {
                            s_vhost.target_kbps = s_vhost.abr.kbps;
                            CV_LOG("rate %d kbps (%s)\n", s_vhost.abr.kbps, s_vhost.abr.why);
                        }
                    }
                    pthread_mutex_unlock(&s_vhost.st.mu);
                }
                break;
            default:
                break;
            }
        }
    }
    return NULL;
}

CV_MAYBE_UNUSED static void* host_enc_main(void* arg)
{
    (void)arg;
#ifdef COOP_HAVE_FFMPEG
    cv_enc e;
    memset(&e, 0, sizeof e);
    int failed_w = 0, failed_h = 0;
    uint64_t last_reopen = 0;
    for (;;) {
        pthread_mutex_lock(&s_in.mu);
        while (!s_in.pending && !s_vhost.stop) pthread_cond_wait(&s_in.cv, &s_in.mu);
        if (s_vhost.stop) { pthread_mutex_unlock(&s_in.mu); break; }
        uint8_t* tb = s_in.buf[0]; s_in.buf[0] = s_in.buf[1]; s_in.buf[1] = tb;
        size_t tc = s_in.cap[0]; s_in.cap[0] = s_in.cap[1]; s_in.cap[1] = tc;
        const int w = s_in.w, h = s_in.h;
        const uint64_t pts = s_in.pts;
        s_in.pending = 0;
        pthread_mutex_unlock(&s_in.mu);
        if (w <= 0 || h <= 0 || (w & 1) || (h & 1)) continue;

        if (e.ctx && (e.w != w || e.h != h)) { enc_close(&e); CV_LOG("frame size %dx%d: encoder again\n", w, h); }
        if (!e.ctx) {
            if (w == failed_w && h == failed_h) continue;
            if (enc_open(&e, w, h, s_vhost.fps, s_vhost.target_kbps > 0 ? s_vhost.target_kbps : s_vhost.kbps)) {
                CV_LOG("no H.264 encoder opened at %dx%d (FFmpeg has none of h264_vaapi/nvenc/amf/qsv/"
                       "videotoolbox/libx264/libopenh264 usable here)\n", w, h);
                failed_w = w; failed_h = h;
                snprintf(s_vhost.codec, sizeof s_vhost.codec, "none (no encoder)");
                continue;
            }
            CV_LOG("encoder %s, %dx%d, %d kbps (preset %d), %d fps hint, %s input, FEC 1/%d, rate %s\n", e.name, w, h,
                   e.kbps, s_vhost.kbps, s_vhost.fps, av_get_pix_fmt_name(e.sw_fmt), s_vhost.fec,
                   e.dyn ? "changed live" : "changed by reopening");
            snprintf(s_vhost.codec, sizeof s_vhost.codec, "%s", e.name);
            s_vhost.idr = 1;
        }
        const uint64_t tnow = cv_now_us();
        /* the adaptive rate: live where the encoder takes it; otherwise a new encoder (an IDR),
         * so only for a real step and not too often -- a cut sooner than a climb */
        { const int want = s_vhost.target_kbps;
          if (want > 0 && want != e.kbps) {
              const int down = want < e.kbps;
              const int step = (want > e.kbps ? want - e.kbps : e.kbps - want) * 100 / (e.kbps ? e.kbps : 1);
              if (e.dyn || (step >= 15 && tnow - last_reopen >= (down ? 400000u : 3000000u))) {
                  const int was = e.kbps;
                  const int r = enc_set_rate(&e, want);
                  if (r < 0) {
                      CV_LOG("%s could not be opened again at %d kbps: from the start\n", s_vhost.codec, want);
                      continue;
                  }
                  if (r == 1) {
                      last_reopen = tnow;
                      s_vhost.reopens++;
                      s_vhost.idr = 1;
                      if (s_vhost.reopens <= 3 || s_vhost.reopens % 20 == 0)
                          CV_LOG("%s opened again: %d -> %d kbps (%u times)\n", e.name, was, want, s_vhost.reopens);
                  }
              }
          } }
        int idr = s_vhost.idr;
        s_vhost.idr = 0;
        if (!idr && s_vhost.idr_pending) {
            if (!s_vhost.have_idr || tnow - s_vhost.last_idr_us >= s_vhost.idr_gap_us) {
                idr = 1;
                s_vhost.idr_pending = 0;
                s_vhost.idr_held = 0;
            } else if (!s_vhost.idr_held) {
                s_vhost.idr_held = 1;
                s_vhost.idr_deferred++;
            }
        }
        if (idr) { s_vhost.idr_pending = 0; s_vhost.idr_held = 0; }
        s_cur_pts = (uint32_t)pts;
        const uint64_t t0 = cv_now_us();
        if (enc_frame(&e, s_in.buf[1], w * 4, (int64_t)pts, idr, host_send_au)) {
            CV_LOG("%s failed on a frame: reopening\n", e.name);
            enc_close(&e);
            continue;
        }
        const uint64_t t1 = cv_now_us();
        pthread_mutex_lock(&s_vhost.st.mu);
        s_vhost.st.work_ms += (double)(t1 - t0) / 1000.0;
        pthread_mutex_unlock(&s_vhost.st.mu);
        /* every 10 s: where a frame's time goes on this side, for docs/coop/PERF_COOP.md
         * (capture -> here is the GPU readback's frame of delay plus the wait for this thread) */
        { static uint64_t since, n, conv, up, enc, send, age, worst;
          const uint64_t total = s_enc_t.conv_us + s_enc_t.up_us + s_enc_t.enc_us;
          n++; conv += s_enc_t.conv_us; up += s_enc_t.up_us; enc += s_enc_t.enc_us; send += s_enc_t.send_us;
          age += t0 > pts ? t0 - pts : 0;
          if (total > worst) worst = total;
          if (!since) since = t1;
          if (t1 - since >= 10000000u) {
              pthread_mutex_lock(&s_in.mu);
              const uint64_t cn = s_in.copy_n, cu = s_in.copy_us, cw = s_in.copy_worst;
              s_in.copy_n = s_in.copy_us = s_in.copy_worst = 0;
              pthread_mutex_unlock(&s_in.mu);
              const double k = 1.0 / (1000.0 * (double)n);
              CV_LOG("host/10s: %llu frames %dx%d (%d slices), convert %.2f + upload %.2f + encode %.2f ms "
                     "(worst %.1f), send %.2f ms, capture->encoder %.1f ms; capture copy %.2f ms (worst %.1f, "
                     "renderer thread)\n", (unsigned long long)n, w, h, e.ctx ? (e.ctx->slices > 0 ? e.ctx->slices : 1) : 0,
                     conv * k, up * k, enc * k, worst / 1000.0, send * k, age * k,
                     cn ? (double)cu / 1000.0 / (double)cn : 0.0, cw / 1000.0);
              since = t1; n = conv = up = enc = send = age = worst = 0;
          } }
    }
    enc_close(&e);
#endif
    return NULL;
}

#ifdef CV_HAVE_CAPTURE
CV_MAYBE_UNUSED static void host_capture_cb(void* user, const void* rgba, int w, int h, int stride, uint64_t pts_us)
{
    (void)user;
    cv_host_submit_rgba(rgba, w, h, stride, pts_us);
}
#endif

void cv_host_submit_rgba(const void* pixels, int width, int height, int stride, uint64_t pts_us)
{
    if (!s_in.open || !pixels || width <= 0 || height <= 0) return;   /* racy peek: cheap when off */
    const size_t need = (size_t)width * (size_t)height * 4u;
    pthread_mutex_lock(&s_in.mu);
    if (!s_in.open) { pthread_mutex_unlock(&s_in.mu); return; }
    if (s_in.cap[0] < need) {
        uint8_t* nb = (uint8_t*)realloc(s_in.buf[0], need);
        if (!nb) { pthread_mutex_unlock(&s_in.mu); return; }
        s_in.buf[0] = nb;
        s_in.cap[0] = need;
    }
    const uint64_t tc = cv_now_us();
    if (stride == width * 4) memcpy(s_in.buf[0], pixels, need);
    else
        for (int y = 0; y < height; y++)
            memcpy(s_in.buf[0] + (size_t)y * width * 4u, (const uint8_t*)pixels + (size_t)y * stride, (size_t)width * 4u);
    { const uint64_t d = cv_now_us() - tc;
      s_in.copy_n++; s_in.copy_us += d; if (d > s_in.copy_worst) s_in.copy_worst = d; }
    if (s_in.pending) s_in.overwritten++;
    s_in.w = width;
    s_in.h = height;
    /* the renderer's clock is CLOCK_MONOTONIC like ours on Linux/macOS; elsewhere stamp it here */
    const uint64_t now = cv_now_us();
    s_in.pts = pts_us && pts_us <= now && now - pts_us < 1000000u ? pts_us : now;
    s_in.pending = 1;
    pthread_cond_signal(&s_in.cv);
    pthread_mutex_unlock(&s_in.mu);
}

/* paced like the client's requests (the session asks when the friend says HELLO again) */
void cv_host_request_keyframe(void) { s_vhost.idr_pending = 1; }
void cv_host_set_local_port(uint16_t port) { s_vhost.local_port = port; }

int cv_host_alternate(void)
{
#ifndef CV_HAVE_CAPTURE
    return 0;
#else
    return s_in.open && s_vhost.mode == RSX_CAPTURE_HIDDEN;
#endif
}

CV_MAYBE_UNUSED static void parse_res(int* w, int* h)
{
    const char* e = getenv("PS3RECOMP_COOP_VRES");
    int a = 0, b = 0;
    if (e && sscanf(e, "%dx%d", &a, &b) == 2 && a >= 16 && b >= 16 && a <= 4096 && b <= 4096) { *w = a; *h = b; }
}

int cv_host_start(const char* peer_addr, uint16_t port, int width, int height, int fps, int kbps)
{
    if (s_in.open) cv_host_stop();
#ifndef COOP_HAVE_FFMPEG
    (void)peer_addr; (void)port; (void)width; (void)height; (void)fps; (void)kbps;
    CV_LOG("built without FFmpeg (libavcodec): no video for the friend. Install the FFmpeg development "
           "files (Fedora: ffmpeg-free-devel or ffmpeg-devel) and rebuild with -DINFAMOUS_COOP=ON\n");
    snprintf(s_vhost.codec, sizeof s_vhost.codec, "none (no FFmpeg)");
    return -1;
#else
    s_vhost.w = width > 0 ? width : 1280;
    s_vhost.h = height > 0 ? height : 720;
    parse_res(&s_vhost.w, &s_vhost.h);
    s_vhost.fps = env_int("PS3RECOMP_COOP_VFPS", fps > 0 ? fps : 60);
    if (s_vhost.fps < 5 || s_vhost.fps > 240) s_vhost.fps = 60;
    s_vhost.kbps = env_int("PS3RECOMP_COOP_VKBPS", kbps > 0 ? kbps : 8000);
    if (s_vhost.kbps < 300 || s_vhost.kbps > 100000) s_vhost.kbps = 8000;
    s_vhost.fec = env_int("PS3RECOMP_COOP_VFEC", 8);
    if (s_vhost.fec < 0 || s_vhost.fec > 64) s_vhost.fec = 8;
    s_vhost.pace = env_int("PS3RECOMP_COOP_VPACE", 1);
    const uint16_t lport = s_vhost.local_port ? s_vhost.local_port : (uint16_t)(CR_DEFAULT_PORT + 1);
    if (!getenv("PS3RECOMP_COOP_VLOG")) av_log_set_level(AV_LOG_ERROR);   /* x264's summary, VAAPI chatter */
    s_vhost.sock = cv_bind(lport, &s_vhost.fam);
    if (s_vhost.sock == COOP_BAD_SOCK) {
        /* taken (both ends on one machine): any port; the client answers to the source */
        s_vhost.sock = cv_bind(0, &s_vhost.fam);
        if (s_vhost.sock != COOP_BAD_SOCK) CV_LOG("host: port %u taken: video from an ephemeral port\n", (unsigned)lport);
    }
    if (s_vhost.sock == COOP_BAD_SOCK) { CV_LOG("host: no UDP socket\n"); return -1; }
    if (cv_resolve(peer_addr, port, s_vhost.fam, &s_vhost.peer)) {
        CV_LOG("host: cannot resolve the friend's address '%s'\n", peer_addr ? peer_addr : "(null)");
        coop_sock_close(s_vhost.sock);
        s_vhost.sock = COOP_BAD_SOCK;
        return -1;
    }
    s_rng ^= (uint32_t)cv_now_us();
    s_vhost.next_id = rnd32() & 0xFFFFFFu;
    s_vhost.stop = 0;
    s_vhost.idr = 1;
    s_vhost.idr_pending = 0;
    s_vhost.idr_held = 0;
    s_vhost.have_idr = 0;
    s_vhost.idr_gap_us = IDR_GAP_MIN_US;
    s_vhost.idr_deferred = 0;
    s_vhost.remote_lat_ms = -1;
    s_vhost.rtt_ms = -1;
    s_vhost.have_report = 0;
    s_vhost.t_missing = 0;
    s_vhost.reopens = 0;
    pthread_mutex_lock(&s_vhost.st.mu);
    { pthread_mutex_t mu = s_vhost.st.mu; memset(&s_vhost.st, 0, sizeof s_vhost.st); s_vhost.st.mu = mu; }
    /* PS3RECOMP_COOP_VABR=0: a fixed rate, the preset's */
    cv_abr_init(&s_vhost.abr, s_vhost.kbps, cv_now_us());
    if (!env_int("PS3RECOMP_COOP_VABR", 1)) s_vhost.abr.min_kbps = s_vhost.abr.max_kbps;
    s_vhost.target_kbps = s_vhost.kbps;
    pthread_mutex_unlock(&s_vhost.st.mu);
    snprintf(s_vhost.codec, sizeof s_vhost.codec, "(opens on the first frame)");
    pthread_mutex_lock(&s_in.mu);
    s_in.open = 1;
    s_in.pending = 0;
    s_in.overwritten = 0;
    pthread_mutex_unlock(&s_in.mu);
    s_vhost.aux_ok = 1;
    s_vhost.th_rx_on = pthread_create(&s_vhost.th_rx, NULL, host_rx_main, NULL) == 0;
    s_vhost.th_enc_on = pthread_create(&s_vhost.th_enc, NULL, host_enc_main, NULL) == 0;
    if (!s_vhost.th_rx_on || !s_vhost.th_enc_on) { CV_LOG("host: no threads\n"); cv_host_stop(); return -1; }
#ifdef CV_HAVE_CAPTURE
    { const char* sp = getenv("PS3RECOMP_COOP_SPLIT");
      s_vhost.mode = sp && sp[0] == '1' ? RSX_CAPTURE_SHOWN : RSX_CAPTURE_HIDDEN;
      rsx_capture_set(s_vhost.mode, s_vhost.w, s_vhost.h, host_capture_cb, NULL); }
#endif
    char a[80];
    cv_addr_str(&s_vhost.peer, a, sizeof a);
    CV_LOG("host: P2's view up to %dx%d at %d kbps (adaptive down to %d) to %s from port %u (%s)\n", s_vhost.w,
           s_vhost.h, s_vhost.kbps, s_vhost.abr.min_kbps, a, (unsigned)lport,
#ifdef CV_HAVE_CAPTURE
           s_vhost.mode == RSX_CAPTURE_SHOWN ? "split screen stays on this screen" : "P2's frames off this screen"
#else
           "no renderer capture in this build: only cv_host_submit_rgba feeds it"
#endif
    );
    return 0;
#endif
}

void cv_host_stop(void)
{
#ifdef CV_HAVE_CAPTURE
    rsx_capture_set(RSX_CAPTURE_OFF, 0, 0, NULL, NULL);
#endif
    s_vhost.aux_ok = 0;
    link_stop();
    pthread_mutex_lock(&s_in.mu);
    const int was = s_in.open;
    s_in.open = 0;
    s_vhost.stop = 1;
    pthread_cond_broadcast(&s_in.cv);
    pthread_mutex_unlock(&s_in.mu);
    if (s_vhost.th_enc_on) pthread_join(s_vhost.th_enc, NULL);
    if (s_vhost.th_rx_on) pthread_join(s_vhost.th_rx, NULL);
    s_vhost.th_enc_on = s_vhost.th_rx_on = 0;
    if (s_vhost.sock != COOP_BAD_SOCK) coop_sock_close(s_vhost.sock);
    s_vhost.sock = COOP_BAD_SOCK;
    s_vhost.mode = 0;
    pthread_mutex_lock(&s_in.mu);
    for (int i = 0; i < 2; i++) { free(s_in.buf[i]); s_in.buf[i] = NULL; s_in.cap[i] = 0; }
    pthread_mutex_unlock(&s_in.mu);
    pthread_mutex_lock(&s_vhost.store_mu);
    for (unsigned i = 0; i < CV_STORE; i++) { free(s_vhost.store[i].data); memset(&s_vhost.store[i], 0, sizeof s_vhost.store[i]); }
    pthread_mutex_unlock(&s_vhost.store_mu);
    if (was) CV_LOG("host: stopped (%u frames the encoder was too busy for, rate %d of %d kbps, %u rate changes, "
                    "%u keyframe requests held back, %u encoder reopens)\n", s_in.overwritten, s_vhost.abr.kbps,
                    s_vhost.abr.max_kbps, s_vhost.abr.decreases + s_vhost.abr.increases, s_vhost.idr_deferred, s_vhost.reopens);
}

/* ========================================= client ========================================== */
typedef struct {
    int      used, complete;
    int      delivered;               /* handed on; kept until reused so late datagrams count as
                                       * arrived (the parity after the last fragment usually is) */
    uint32_t id, bytes, pts;
    uint8_t  flags, group;
    uint16_t ndata, ngroups, ngot;
    uint8_t* buf;
    size_t   cap;
    uint8_t* par;
    size_t   parcap;
    uint8_t  got[CV_MAX_FRAGS];
    uint8_t  pgot[CV_MAX_FRAGS];
    uint8_t  fecd[CV_MAX_FRAGS];      /* rebuilt by FEC before it came: its arrival still counts */
    uint16_t first_pass;              /* datagrams that arrived the first time (loss accounting) */
    uint64_t first_us, last_us;
    uint64_t nack_us;
    int      nacks;
} cv_slot;

typedef struct { uint8_t* data; int size; uint32_t pts; int key; } cv_au;

static struct {
    coop_sock_t     sock;
    int             fam;
    cv_addr         host;             /* where reports/NACKs go: the source of the video */
    int             have_host;
    cv_addr         hello_to;         /* cv_client_start_to */
    int             hello;
    pthread_t       th_rx, th_dec;
    int             th_rx_on, th_dec_on;
    volatile int    stop;
    int             open;
    cv_slot*        slots;            /* CV_SLOTS */
    int             have_base, need_key;
    uint32_t        next;             /* the frame to hand to the decoder next */
    uint64_t        gap_us;           /* when a later frame showed up while `next` was not complete */
    uint64_t        keyreq_us, report_us, hello_us, video_us;
    double          frame_gap_us;     /* EMA of the time between frames: the jitter wait */
    uint64_t        last_frame_us;
    /* decoder queue */
    pthread_mutex_t qmu;
    pthread_cond_t  qcv;
    cv_au           q[CV_QUEUE];
    unsigned        qh, qt;
    volatile int    dec_reset;        /* 1: the decoder lost the thread, drop until a keyframe;
                                       * 2: it concealed an error, ask for one and keep showing */
    uint32_t        last_dec_pts;
    uint64_t        last_dec_us;
    uint32_t        decoded;
    cv_counters     st;
    char            codec[32];
    /* since the last report (the receive thread's own): datagrams expected / first time, bytes */
    uint32_t        iexp, igot, ibytes;
    uint64_t        ireport_us;
    /* one-way delay (modular, relative to the first datagram's) and its minimum in 2 s buckets */
    int             owd_have;
    uint32_t        owd_ref;
    int32_t         owd_min[5];
    int             owd_bucket;
    uint64_t        owd_bucket_us;
    double          iq_sum;
    uint32_t        iq_n;
    int             queue_ms;
    uint32_t        newest_sent;      /* host clock (us) the newest datagram left at */
    uint64_t        newest_arr;
    uint64_t        any_us;           /* anything from the host (video or audio) */
    cv_aux_fn       aux;
    /* capture -> on screen, modular (cv_client_video_transit) */
    volatile int    vt_have;
    volatile uint32_t vt_ref;
    volatile double vt_ema;
} s_cl = { .sock = COOP_BAD_SOCK, .qmu = PTHREAD_MUTEX_INITIALIZER, .qcv = PTHREAD_COND_INITIALIZER,
           .st = { .mu = PTHREAD_MUTEX_INITIALIZER } };

/* The triple buffer between the decoder and whoever shows it: the decoder's 4:2:0 planes as they
 * came (Y, then NV12's interleaved chroma or I420's U and V), no colour conversion on the CPU.
 * The presenter hands them to SDL as a YUV texture (the GPU converts); cv_client_take_rgba
 * converts on its caller's thread, into its own buffer. */
enum { CV_OUT_NV12 = 0, CV_OUT_I420 = 1 };
static struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;               /* a frame became ready (cv_present_wait) */
    uint8_t*        buf[3];
    size_t          cap[3];
    int             w[3], h[3];
    int             fmt[3], full[3];
    uint32_t        pts[3];
    uint64_t        done_us[3];       /* when the decoder finished it (decoded -> shown) */
    int             back, ready, front, fresh;
    uint32_t        dec_n, dec_dropped;   /* this window: decoded; replaced before anyone took them */
    uint64_t        dec_us, dec_worst;
} s_out = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .back = 0, .ready = 1, .front = 2 };
static uint8_t* s_rgba;               /* cv_client_take_rgba's picture */
static size_t   s_rgba_cap;

static void cl_sendto(const cv_addr* to, const uint8_t* p, size_t n)
{
    uint8_t b[CV_DGRAM + CAUTH_MAC];
    if (n > CV_DGRAM) return;
    memcpy(b, p, n);
    n = seal(b, n);
    sendto(s_cl.sock, (const char*)b, (int)n, 0, (const struct sockaddr*)&to->ss, (int)to->len);
}

static void cl_send(const uint8_t* p, size_t n)
{
    if (!s_cl.have_host) return;
    cl_sendto(&s_cl.host, p, n);
}

static void cl_keyreq(uint64_t now)
{
    if (now - s_cl.keyreq_us < 100000u) return;   /* 10/s at most; repeated until a keyframe comes */
    s_cl.keyreq_us = now;
    uint8_t p[8];
    put16(p, CV_MAGIC); p[2] = CV_T_KEYREQ; p[3] = 0;
    put32(p + 4, s_cl.next);
    cl_send(p, sizeof p);
}

static void slot_free(cv_slot* s) { s->used = 0; s->complete = 0; s->delivered = 0; }

static void q_push(const cv_slot* s)
{
    pthread_mutex_lock(&s_cl.qmu);
    if (s_cl.qt - s_cl.qh >= CV_QUEUE) {
        /* the decoder fell far behind: everything queued is late; start over at a keyframe */
        while (s_cl.qh != s_cl.qt) { free(s_cl.q[s_cl.qh % CV_QUEUE].data); s_cl.qh++; }
        s_cl.need_key = 1;
        pthread_mutex_unlock(&s_cl.qmu);
        return;
    }
    cv_au* a = &s_cl.q[s_cl.qt % CV_QUEUE];
    a->data = (uint8_t*)malloc(s->bytes);
    if (!a->data) { pthread_mutex_unlock(&s_cl.qmu); return; }
    memcpy(a->data, s->buf, s->bytes);
    a->size = (int)s->bytes;
    a->pts = s->pts;
    a->key = (s->flags & CV_F_KEY) != 0;
    s_cl.qt++;
    pthread_cond_signal(&s_cl.qcv);
    pthread_mutex_unlock(&s_cl.qmu);
}

static void cl_account(const cv_slot* s)
{
    s_cl.iexp += (uint32_t)s->ndata + s->ngroups;
    s_cl.igot += s->first_pass;
    pthread_mutex_lock(&s_cl.st.mu);
    s_cl.st.exp[s_cl.st.bucket] += (uint32_t)s->ndata + s->ngroups;
    s_cl.st.got[s_cl.st.bucket] += s->first_pass;
    pthread_mutex_unlock(&s_cl.st.mu);
}

static cv_slot* slot_of(uint32_t id)
{
    cv_slot* s = &s_cl.slots[id % CV_SLOTS];
    return s->used && !s->delivered && s->id == id ? s : NULL;
}

/* a slot about to hold another frame (or be dropped): a delivered one is accounted now; one
 * still assembling was lost. Returns 1 if it was lost. */
static int slot_retire(cv_slot* s)
{
    if (!s->used) return 0;
    const int lost = !s->delivered;
    if (s->delivered) cl_account(s);
    slot_free(s);
    return lost;
}

/* with exactly one data fragment of a group missing and its parity in, rebuild it */
static void slot_fec(cv_slot* s, uint16_t g)
{
    if (!s->group || g >= s->ngroups || !s->pgot[g]) return;
    const uint32_t a = (uint32_t)g * s->group, b = a + s->group < s->ndata ? a + s->group : s->ndata;
    int miss = -1;
    for (uint32_t k = a; k < b; k++) if (!s->got[k]) { if (miss >= 0) return; miss = (int)k; }
    if (miss < 0) return;
    uint8_t tmp[CV_PAYLOAD];
    memcpy(tmp, s->par + (size_t)g * CV_PAYLOAD, CV_PAYLOAD);
    for (uint32_t k = a; k < b; k++) {
        if ((int)k == miss) continue;
        const size_t off = (size_t)k * CV_PAYLOAD;
        const size_t n = s->bytes - off < CV_PAYLOAD ? s->bytes - off : CV_PAYLOAD;
        for (size_t i = 0; i < n; i++) tmp[i] ^= s->buf[off + i];
    }
    const size_t off = (size_t)miss * CV_PAYLOAD;
    const size_t n = s->bytes - off < CV_PAYLOAD ? s->bytes - off : CV_PAYLOAD;
    memcpy(s->buf + off, tmp, n);
    s->got[miss] = 1;
    s->fecd[miss] = 1;
    s->ngot++;
    pthread_mutex_lock(&s_cl.st.mu);
    s_cl.st.fec++;
    pthread_mutex_unlock(&s_cl.st.mu);
}

static void cl_nack(cv_slot* s, uint32_t id, uint64_t now)
{
    uint8_t p[CV_DGRAM];
    put16(p, CV_MAGIC); p[2] = CV_T_NACK; p[3] = 0;
    put32(p + 4, id);
    int c = 0;
    if (!s) {
        put16(p + 8, 0xFFFF);
        cl_send(p, 10);
    } else {
        for (uint16_t i = 0; i < s->ndata && c < (CV_DGRAM - 10 - CAUTH_MAC) / 2; i++) {
            if (s->got[i]) continue;
            /* a hole its group's parity will fill is not asked for */
            if (s->group) {
                const uint16_t g = (uint16_t)(i / s->group);
                const uint32_t a = (uint32_t)g * s->group, b = a + s->group < s->ndata ? a + s->group : s->ndata;
                int miss = 0;
                for (uint32_t k = a; k < b; k++) miss += !s->got[k];
                if (miss == 1 && s->pgot[g]) continue;
            }
            put16(p + 10 + 2 * c, i);
            c++;
        }
        if (!c) return;
        put16(p + 8, (uint16_t)c);
        cl_send(p, (size_t)(10 + 2 * c));
        s->nack_us = now;
        s->nacks++;
    }
    pthread_mutex_lock(&s_cl.st.mu);
    s_cl.st.nacks++;
    pthread_mutex_unlock(&s_cl.st.mu);
}

/* hand every frame that is ready, in order; wait at most the jitter time for a missing one */
static void cl_deliver(uint64_t now)
{
    static int fixed_ms = -2;   /* PS3RECOMP_COOP_VJITTER_MS, else one frame interval (8..40 ms) */
    if (fixed_ms == -2) fixed_ms = env_int("PS3RECOMP_COOP_VJITTER_MS", -1);
    const double jit = s_cl.frame_gap_us < 8000.0 ? 8000.0 : s_cl.frame_gap_us > 40000.0 ? 40000.0 : s_cl.frame_gap_us;
    const uint64_t wait = fixed_ms >= 0 ? (uint64_t)fixed_ms * 1000u : (uint64_t)jit;
    for (;;) {
        cv_slot* s = slot_of(s_cl.next);
        if (s && s->complete) {
            if (s_cl.need_key && !(s->flags & CV_F_KEY)) {
                pthread_mutex_lock(&s_cl.st.mu); s_cl.st.stale++; pthread_mutex_unlock(&s_cl.st.mu);
                cl_keyreq(now);
            } else {
                if (s->flags & CV_F_KEY) s_cl.need_key = 0;
                q_push(s);
            }
            s->delivered = 1;   /* accounted when the slot is reused */
            s_cl.next++;
            s_cl.gap_us = 0;
            continue;
        }
        /* `next` is not here: anything later? */
        int later = 0;
        for (unsigned i = 0; i < CV_SLOTS; i++) {
            const cv_slot* o = &s_cl.slots[i];
            if (o->used && !o->delivered && (int32_t)(o->id - s_cl.next) > 0) { later = 1; break; }
        }
        if (s && !later) {
            /* the tail of `next` is late and nothing came after it: ask once it is overdue */
            if (now - s->last_us > 4000u && (!s->nacks || (now - s->nack_us > 15000u && s->nacks < 3)))
                cl_nack(s, s_cl.next, now);
            return;
        }
        if (!later) return;
        if (!s_cl.gap_us) {
            s_cl.gap_us = now;
            cl_nack(s, s_cl.next, now);
        } else if (s && now - s->nack_us > 10000u && s->nacks < 3) {
            cl_nack(s, s_cl.next, now);
        }
        /* a keyframe with holes is worth waiting for (resends) rather than asking for another,
         * which would be as big and come through the same loss */
        const uint64_t kwait = s && (s->flags & CV_F_KEY) && wait < 150000u ? 150000u : wait;
        if (s && (s->flags & CV_F_KEY) && now - s->nack_us > 30000u && s->nacks < 6 && s->nacks >= 3)
            cl_nack(s, s_cl.next, now);
        if (now - s_cl.gap_us < kwait) return;
        /* gave up on it: everything after it until a keyframe is undecodable */
        if (s) { cl_account(s); slot_free(s); }
        pthread_mutex_lock(&s_cl.st.mu); s_cl.st.frames_lost++; pthread_mutex_unlock(&s_cl.st.mu);
        s_cl.next++;
        s_cl.gap_us = 0;
        s_cl.need_key = 1;
        cl_keyreq(now);
    }
}

static void cl_on_video(const uint8_t* p, long n, uint64_t now)
{
    if (n < CV_HDR) return;
    const uint8_t type = p[2], flags = p[3];
    const uint32_t id = get32(p + 4), bytes = get32(p + 12), pts = get32(p + 16);
    const uint16_t idx = get16(p + 8), ndata = get16(p + 10);
    const uint8_t group = p[20];
    if (!bytes || bytes > CV_MAX_FRAME || ndata != (bytes + CV_PAYLOAD - 1) / CV_PAYLOAD) return;
    const uint16_t ngroups = group ? (uint16_t)((ndata + group - 1) / group) : 0;
    if (type == CV_T_VIDEO && idx >= ndata) return;
    if (type == CV_T_PARITY && idx >= ngroups) return;
    { /* one-way delay: arrival - (capture + the send offset), on two clocks; only its rise over
       * the minimum of the last 10 s means anything (a queue somewhere on the path) */
      const uint32_t sent = pts + 10u * ((uint32_t)p[21] | (uint32_t)p[22] << 8 | (uint32_t)p[23] << 16);
      const uint32_t owd = (uint32_t)now - sent;
      if (!s_cl.owd_have) {
          s_cl.owd_have = 1;
          s_cl.owd_ref = owd;
          for (int i = 0; i < 5; i++) s_cl.owd_min[i] = INT32_MAX;
          s_cl.owd_bucket_us = now;
      }
      if (now - s_cl.owd_bucket_us >= 2000000u) {
          s_cl.owd_bucket_us = now;
          s_cl.owd_bucket = (s_cl.owd_bucket + 1) % 5;
          s_cl.owd_min[s_cl.owd_bucket] = INT32_MAX;
      }
      const int32_t rel = (int32_t)(owd - s_cl.owd_ref);
      if (rel < s_cl.owd_min[s_cl.owd_bucket]) s_cl.owd_min[s_cl.owd_bucket] = rel;
      int32_t mn = INT32_MAX;
      for (int i = 0; i < 5; i++) if (s_cl.owd_min[i] < mn) mn = s_cl.owd_min[i];
      s_cl.iq_sum += (double)(rel - mn);
      s_cl.iq_n++;
      s_cl.newest_sent = sent;
      s_cl.newest_arr = now; }
    if (!s_cl.have_base) {
        s_cl.have_base = 1;
        s_cl.next = id;
        s_cl.need_key = 1;      /* whatever comes first, decoding starts at a keyframe */
    }
    const int32_t ahead = (int32_t)(id - s_cl.next);
    if (ahead < 0 && ahead > -64) {
        /* already handed on or given up: a late resend, or the parity after the frame was whole
         * (that one arrived: it counts as such for the loss) */
        cv_slot* d = &s_cl.slots[id % CV_SLOTS];
        if (d->used && d->delivered && d->id == id && !(flags & CV_F_RESENT)) {
            if (type == CV_T_VIDEO && idx < d->ndata && d->fecd[idx]) { d->fecd[idx] = 0; d->first_pass++; }
            else if (type == CV_T_PARITY && idx < d->ngroups && !d->pgot[idx]) { d->pgot[idx] = 1; d->first_pass++; }
        }
        return;
    }
    if (ahead < 0 || ahead >= (int32_t)CV_SLOTS) {
        /* far behind: the host restarted its numbering (cv_host_start again) */
        /* far ahead of what is waiting: the stream moved on (a long stall); restart there */
        for (unsigned i = 0; i < CV_SLOTS; i++) {
            if (slot_retire(&s_cl.slots[i])) {
                pthread_mutex_lock(&s_cl.st.mu); s_cl.st.frames_lost++; pthread_mutex_unlock(&s_cl.st.mu);
            }
        }
        s_cl.next = id;
        s_cl.need_key = 1;
        s_cl.gap_us = 0;
    }
    cv_slot* s = &s_cl.slots[id % CV_SLOTS];
    if (!s->used || s->delivered || s->id != id) {
        if (s->used && s->delivered && s->id == id) return;   /* a duplicate of a delivered frame */
        if (slot_retire(s)) { pthread_mutex_lock(&s_cl.st.mu); s_cl.st.frames_lost++; pthread_mutex_unlock(&s_cl.st.mu); }
        if (s->cap < bytes) {
            uint8_t* nb = (uint8_t*)realloc(s->buf, bytes);
            if (!nb) return;
            s->buf = nb; s->cap = bytes;
        }
        const size_t pc = (size_t)ngroups * CV_PAYLOAD;
        if (pc && s->parcap < pc) {
            uint8_t* nb = (uint8_t*)realloc(s->par, pc);
            if (!nb) return;
            s->par = nb; s->parcap = pc;
        }
        s->used = 1; s->complete = 0;
        s->id = id; s->bytes = bytes; s->pts = pts; s->flags = flags & CV_F_KEY; s->group = group;
        s->ndata = ndata; s->ngroups = ngroups; s->ngot = 0; s->first_pass = 0;
        memset(s->got, 0, ndata);
        memset(s->fecd, 0, ndata);
        if (ngroups) memset(s->pgot, 0, ngroups);
        s->first_us = now; s->nack_us = 0; s->nacks = 0;
        /* frame pacing: the EMA of the gap between frames sets the jitter wait */
        if (s_cl.last_frame_us && now > s_cl.last_frame_us) {
            const double g = (double)(now - s_cl.last_frame_us);
            s_cl.frame_gap_us = s_cl.frame_gap_us > 0 ? s_cl.frame_gap_us * 0.9 + g * 0.1 : g;
        }
        s_cl.last_frame_us = now;
    } else if (s->bytes != bytes || s->ndata != ndata || s->group != group) {
        return;                 /* the same id with another shape: not ours */
    }
    s->last_us = now;
    const size_t plen = (size_t)(n - CV_HDR);
    /* arrivals count for the loss whatever FEC or completion already did */
    if (type == CV_T_VIDEO && s->got[idx]) {
        if (s->fecd[idx] && !(flags & CV_F_RESENT)) { s->fecd[idx] = 0; s->first_pass++; }
        return;
    }
    if (s->complete) {
        if (type == CV_T_PARITY && !s->pgot[idx]) { s->pgot[idx] = 1; s->first_pass++; }
        return;
    }
    if (type == CV_T_VIDEO) {
        const size_t off = (size_t)idx * CV_PAYLOAD;
        const size_t want = bytes - off < CV_PAYLOAD ? bytes - off : CV_PAYLOAD;
        if (plen != want) return;
        memcpy(s->buf + off, p + CV_HDR, want);
        s->got[idx] = 1;
        s->ngot++;
        if (!(flags & CV_F_RESENT)) s->first_pass++;
        if (group) slot_fec(s, (uint16_t)(idx / group));
    } else {
        if (s->pgot[idx] || plen != CV_PAYLOAD) return;
        memcpy(s->par + (size_t)idx * CV_PAYLOAD, p + CV_HDR, CV_PAYLOAD);
        s->pgot[idx] = 1;
        s->first_pass++;
        slot_fec(s, idx);
    }
    if (s->ngot == s->ndata) s->complete = 1;
}

static void cl_report(uint64_t now)
{
    if (now - s_cl.report_us < CV_REPORT_MS * 1000u) return;
    s_cl.report_us = now;
    uint8_t p[CV_REPORT_BYTES];
    put16(p, CV_MAGIC); p[2] = CV_T_REPORT; p[3] = 0;
    pthread_mutex_lock(&s_cl.st.mu);
    ctr_tick(&s_cl.st, now);
    put32(p + 4, (uint32_t)(s_cl.st.loss_pct * 100.0f));
    put32(p + 8, s_cl.st.kbps);
    pthread_mutex_unlock(&s_cl.st.mu);
    put32(p + 12, s_cl.decoded);
    put32(p + 16, s_cl.last_dec_pts);
    put32(p + 20, s_cl.last_dec_us ? (uint32_t)(now - s_cl.last_dec_us) : 0);
    /* since the previous report */
    const uint64_t iv = s_cl.ireport_us ? now - s_cl.ireport_us : CV_REPORT_MS * 1000u;
    s_cl.queue_ms = s_cl.iq_n ? (int)(s_cl.iq_sum / s_cl.iq_n / 1000.0) : s_cl.queue_ms;
    put32(p + 24, s_cl.iexp);
    put32(p + 28, s_cl.igot);
    put32(p + 32, s_cl.ibytes);
    put16(p + 36, (uint16_t)(s_cl.queue_ms < 0 ? 0 : s_cl.queue_ms > 65535 ? 65535 : s_cl.queue_ms));
    put16(p + 38, (uint16_t)(iv / 1000u > 65535u ? 65535u : iv / 1000u));
    put32(p + 40, s_cl.newest_sent);
    put32(p + 44, s_cl.newest_arr ? (uint32_t)(now - s_cl.newest_arr) : 0);
    s_cl.iexp = s_cl.igot = s_cl.ibytes = 0;
    s_cl.iq_sum = 0;
    s_cl.iq_n = 0;
    s_cl.ireport_us = now;
    cl_send(p, sizeof p);
}

CV_MAYBE_UNUSED static void* cl_rx_main(void* arg)
{
    (void)arg;
    uint8_t p[CV_DGRAM + 64];
    while (!s_cl.stop) {
        const int ready = cv_wait_readable(s_cl.sock, 2);
        uint64_t now = cv_now_us();
        if (ready) {
            cv_addr from;
            long n;
            while ((n = cv_recvfrom(s_cl.sock, p, sizeof p, &from)) >= 4) {
                if (get16(p) != CV_MAGIC) continue;
                /* from the host the session reached, nobody else */
                if (s_cl.hello && !cv_same_ip(&from, &s_cl.hello_to)) continue;
                if (p[2] == CV_T_AUDIO) {
                    /* the host's sound on the same socket (coop_audio.c) */
                    s_cl.any_us = now;
                    const cv_aux_fn fn = s_cl.aux;
                    if (fn) fn(p, n, now);
                    continue;
                }
                if (p[2] != CV_T_VIDEO && p[2] != CV_T_PARITY) continue;
                if (!s_cl.have_host || memcmp(&from.ss, &s_cl.host.ss, from.len)) {
                    char a[80];
                    cv_addr_str(&from, a, sizeof a);
                    if (!s_cl.have_host) CV_LOG("client: video from %s\n", a);
                    s_cl.host = from;
                    s_cl.have_host = 1;
                }
                pthread_mutex_lock(&s_cl.st.mu);
                s_cl.st.bytes += (uint64_t)n + 28;
                pthread_mutex_unlock(&s_cl.st.mu);
                s_cl.ibytes += (uint32_t)n + 28u;
                s_cl.video_us = s_cl.any_us = now;
                cl_on_video(p, n, now);
            }
            now = cv_now_us();
        }
        if (s_cl.dec_reset) {
            if (s_cl.dec_reset == 1) s_cl.need_key = 1;
            else if (s_cl.have_host) { s_cl.keyreq_us = 0; cl_keyreq(now); }
            s_cl.dec_reset = 0;
        }
        if (s_cl.have_base) cl_deliver(now);
        if (s_cl.need_key && s_cl.have_host) cl_keyreq(now);
        if (s_cl.have_host) cl_report(now);
        if (s_cl.hello && (!s_cl.any_us || now - s_cl.any_us > 3000000u) && now - s_cl.hello_us >= 1000000u) {
            s_cl.hello_us = now;
            uint8_t h[4];
            put16(h, CV_MAGIC); h[2] = CV_T_HELLO; h[3] = 0;
            cl_sendto(&s_cl.hello_to, h, 4);
        }
    }
    return NULL;
}

/* ---- decoder ------------------------------------------------------------------------------ */
#ifdef COOP_HAVE_FFMPEG
static enum AVPixelFormat s_hw_fmt = AV_PIX_FMT_NONE;
static enum AVPixelFormat dec_get_format(AVCodecContext* c, const enum AVPixelFormat* f)
{
    (void)c;
    for (const enum AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; p++) if (*p == s_hw_fmt) return *p;
    for (const enum AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; p++)
        if (!(av_pix_fmt_desc_get(*p)->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    return AV_PIX_FMT_NONE;
}

/* PS3RECOMP_COOP_VDEC: unset/"auto" the GPU's decoder (VAAPI, D3D11VA, VideoToolbox) when it
 * opens, else software; "hw" the same; "sw" software only. A GPU decoder that FFmpeg cannot set
 * up for the stream falls back inside FFmpeg (dec_get_format is asked again without it); one
 * that keeps failing on frames is replaced by software (cl_dec_main). */
static AVCodecContext* dec_open(int allow_hw)
{
    const AVCodec* c = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!c) return NULL;
    AVCodecContext* x = avcodec_alloc_context3(c);
    if (!x) return NULL;
    x->flags |= AV_CODEC_FLAG_LOW_DELAY;
    /* No AV_CODEC_FLAG2_FAST: with slice threads it skips the deblocking across slice edges, the
     * reference drifts from the encoder's and the picture degrades until the next IDR (a 4-slice
     * h264_vaapi stream: 32.4 dB against 37.8; ffmpeg -flags2 fast changes the decoded MD5). */
    x->thread_type = FF_THREAD_SLICE;   /* frame threads would hold frames back */
    x->thread_count = 4;
    const char* hw = getenv("PS3RECOMP_COOP_VDEC");
    s_hw_fmt = AV_PIX_FMT_NONE;
    snprintf(s_cl.codec, sizeof s_cl.codec, "h264 (software)");
    if (allow_hw && !(hw && !strcmp(hw, "sw"))) {
#if defined(__APPLE__)
        const enum AVHWDeviceType t = AV_HWDEVICE_TYPE_VIDEOTOOLBOX;
#elif defined(_WIN32)
        const enum AVHWDeviceType t = AV_HWDEVICE_TYPE_D3D11VA;
#else
        const enum AVHWDeviceType t = AV_HWDEVICE_TYPE_VAAPI;
#endif
        for (int i = 0;; i++) {
            const AVCodecHWConfig* cfg = avcodec_get_hw_config(c, i);
            if (!cfg) break;
            if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && cfg->device_type == t) {
                AVBufferRef* dev = NULL;
                if (av_hwdevice_ctx_create(&dev, t, NULL, NULL, 0) >= 0) {
                    x->hw_device_ctx = dev;
                    s_hw_fmt = cfg->pix_fmt;
                    x->get_format = dec_get_format;
                    snprintf(s_cl.codec, sizeof s_cl.codec, "h264 (%s)", av_hwdevice_get_type_name(t));
                }
                break;
            }
        }
    }
    if (avcodec_open2(x, c, NULL) < 0) { avcodec_free_context(&x); return NULL; }
    return x;
}

static void copy_plane(uint8_t* d, int dstride, const uint8_t* s, int sstride, int bytes, int rows)
{
    if (dstride == sstride && dstride == bytes) { memcpy(d, s, (size_t)bytes * (size_t)rows); return; }
    for (int y = 0; y < rows; y++) memcpy(d + (size_t)y * dstride, s + (size_t)y * sstride, (size_t)bytes);
}

/* The planes into the back buffer, packed (Y w wide; NV12 chroma cw*2, I420 U and V cw each). */
static void dec_output(const AVFrame* f, uint64_t t0)
{
    const int w = f->width, h = f->height;
    const enum AVPixelFormat fmt = (enum AVPixelFormat)f->format;
    const int full = f->color_range == AVCOL_RANGE_JPEG || fmt == AV_PIX_FMT_YUVJ420P;
    const int nv12 = fmt == AV_PIX_FMT_NV12;
    if ((!nv12 && fmt != AV_PIX_FMT_YUV420P && fmt != AV_PIX_FMT_YUVJ420P) || w <= 0 || h <= 0) {
        static int said;
        if (!said++) CV_LOG("client: decoder gives %s, not 4:2:0 8-bit: frames dropped\n", av_get_pix_fmt_name(fmt));
        return;
    }
    const int cw = (w + 1) / 2, ch = (h + 1) / 2;
    const size_t ysz = (size_t)w * h, need = ysz + (size_t)cw * ch * 2u;
    const int b = s_out.back;
    if (s_out.cap[b] < need) {
        uint8_t* nb = (uint8_t*)realloc(s_out.buf[b], need);
        if (!nb) return;
        s_out.buf[b] = nb;
        s_out.cap[b] = need;
    }
    uint8_t* d = s_out.buf[b];
    copy_plane(d, w, f->data[0], f->linesize[0], w, h);
    if (nv12) copy_plane(d + ysz, cw * 2, f->data[1], f->linesize[1], cw * 2, ch);
    else {
        copy_plane(d + ysz, cw, f->data[1], f->linesize[1], cw, ch);
        copy_plane(d + ysz + (size_t)cw * ch, cw, f->data[2], f->linesize[2], cw, ch);
    }
    s_out.w[b] = w;
    s_out.h[b] = h;
    s_out.fmt[b] = nv12 ? CV_OUT_NV12 : CV_OUT_I420;
    s_out.full[b] = full;
    s_out.pts[b] = (uint32_t)f->pts;
    const uint64_t now = cv_now_us();
    s_out.done_us[b] = now;
    pthread_mutex_lock(&s_out.mu);
    if (s_out.fresh) s_out.dec_dropped++;
    s_out.back = s_out.ready;
    s_out.ready = b;
    s_out.fresh = 1;
    s_out.dec_n++;
    s_out.dec_us += now - t0;
    if (now - t0 > s_out.dec_worst) s_out.dec_worst = now - t0;
    pthread_cond_broadcast(&s_out.cv);
    pthread_mutex_unlock(&s_out.mu);
}
#endif

CV_MAYBE_UNUSED static void* cl_dec_main(void* arg)
{
    (void)arg;
#ifdef COOP_HAVE_FFMPEG
    AVCodecContext* x = dec_open(1);
    AVPacket* pkt = av_packet_alloc();
    AVFrame* fr = av_frame_alloc();
    AVFrame* sw = av_frame_alloc();
    if (!x || !pkt || !fr || !sw) CV_LOG("client: no H.264 decoder in this FFmpeg\n");
    else CV_LOG("client: decoder %s\n", s_cl.codec);
    int need_key = 1;
    int hw_fail = 0, said_sw = 0;
    /* the GPU decoder failed this often in a row: software from the next keyframe on */
    #define CV_HW_FAILS 3
    #define CV_TO_SOFTWARE(why) do { \
        CV_LOG("client: %s failed %d times (%s): software decoder\n", s_cl.codec, hw_fail, why); \
        avcodec_free_context(&x); \
        x = dec_open(0); \
        hw_fail = 0; need_key = 1; s_cl.dec_reset = 1; \
        if (!x) CV_LOG("client: no software H.264 decoder either\n"); \
    } while (0)
    for (;;) {
        pthread_mutex_lock(&s_cl.qmu);
        while (s_cl.qh == s_cl.qt && !s_cl.stop) pthread_cond_wait(&s_cl.qcv, &s_cl.qmu);
        if (s_cl.stop) { pthread_mutex_unlock(&s_cl.qmu); break; }
        cv_au a = s_cl.q[s_cl.qh % CV_QUEUE];
        s_cl.qh++;
        pthread_mutex_unlock(&s_cl.qmu);
        if (!x || !pkt || !fr || !sw) { free(a.data); continue; }
        if (need_key && !a.key) { free(a.data); continue; }
        need_key = 0;
        const uint64_t t0 = cv_now_us();
        pkt->data = a.data;
        pkt->size = a.size;
        pkt->pts = a.pts;
        int r = avcodec_send_packet(x, pkt);
        free(a.data);
        pkt->data = NULL;
        pkt->size = 0;
        if (r < 0 && r != AVERROR(EAGAIN)) {
            need_key = 1;
            s_cl.dec_reset = 1;
            if (x->hw_device_ctx && ++hw_fail >= CV_HW_FAILS) { CV_TO_SOFTWARE("packets"); continue; }
            avcodec_flush_buffers(x);
            continue;
        }
        while ((r = avcodec_receive_frame(x, fr)) == 0) {
            const AVFrame* out = fr;
            if (fr->hw_frames_ctx) {
                av_frame_unref(sw);
                if (av_hwframe_transfer_data(sw, fr, 0) < 0) { av_frame_unref(fr); ++hw_fail; continue; }
                sw->pts = fr->pts;
                sw->color_range = fr->color_range;
                out = sw;
            } else if (x->hw_device_ctx && !said_sw) {
                /* FFmpeg could not set the GPU up for this stream and went on in software */
                said_sw = 1;
                snprintf(s_cl.codec, sizeof s_cl.codec, "h264 (software, no GPU)");
                CV_LOG("client: the GPU decoder did not take the stream: software\n");
            }
            hw_fail = 0;
            if (fr->decode_error_flags && !s_cl.dec_reset) s_cl.dec_reset = 2;   /* concealed: shown; an IDR cleans up */
            dec_output(out, t0);
            const uint64_t now = cv_now_us();
            s_cl.last_dec_pts = (uint32_t)fr->pts;
            s_cl.last_dec_us = now;
            s_cl.decoded++;
            pthread_mutex_lock(&s_cl.st.mu);
            s_cl.st.frames++;
            s_cl.st.frames_total++;
            s_cl.st.work_ms += (double)(now - t0) / 1000.0;
            s_cl.st.latency_ms = (int)((uint32_t)now - (uint32_t)fr->pts) / 1000;
            pthread_mutex_unlock(&s_cl.st.mu);
            av_frame_unref(fr);
        }
        if (hw_fail >= CV_HW_FAILS && x && x->hw_device_ctx) CV_TO_SOFTWARE("frames out of the GPU");
    }
    #undef CV_TO_SOFTWARE
    #undef CV_HW_FAILS
    av_frame_free(&sw);
    av_frame_free(&fr);
    av_packet_free(&pkt);
    if (x) avcodec_free_context(&x);
#endif
    return NULL;
}

int cv_client_start_to(uint16_t port, const char* host_addr)
{
    if (s_cl.open) cv_client_stop();
#ifndef COOP_HAVE_FFMPEG
    (void)port; (void)host_addr;
    CV_LOG("built without FFmpeg (libavcodec): cannot decode the host's video. Install the FFmpeg "
           "development files and rebuild with -DINFAMOUS_COOP=ON\n");
    snprintf(s_cl.codec, sizeof s_cl.codec, "none (no FFmpeg)");
    return -1;
#else
    if (!getenv("PS3RECOMP_COOP_VLOG")) av_log_set_level(AV_LOG_ERROR);
    s_cl.sock = cv_bind(port, &s_cl.fam);
    if (s_cl.sock == COOP_BAD_SOCK) { CV_LOG("client: no UDP socket on port %u\n", (unsigned)port); return -1; }
    s_cl.slots = (cv_slot*)calloc(CV_SLOTS, sizeof *s_cl.slots);
    if (!s_cl.slots) { coop_sock_close(s_cl.sock); s_cl.sock = COOP_BAD_SOCK; return -1; }
    s_cl.hello = host_addr && *host_addr && !cv_resolve(host_addr, port, s_cl.fam, &s_cl.hello_to);
    if (host_addr && *host_addr && !s_cl.hello) CV_LOG("client: cannot resolve '%s': no hello\n", host_addr);
    s_cl.have_host = 0;
    s_cl.have_base = 0;
    s_cl.need_key = 1;
    s_cl.gap_us = s_cl.keyreq_us = s_cl.report_us = s_cl.hello_us = s_cl.video_us = s_cl.any_us = 0;
    s_cl.iexp = s_cl.igot = s_cl.ibytes = 0;
    s_cl.ireport_us = 0;
    s_cl.owd_have = 0;
    s_cl.owd_bucket = 0;
    s_cl.iq_sum = 0;
    s_cl.iq_n = 0;
    s_cl.queue_ms = -1;
    s_cl.newest_sent = 0;
    s_cl.newest_arr = 0;
    s_cl.vt_have = 0;
    s_cl.frame_gap_us = 0;
    s_cl.last_frame_us = 0;
    s_cl.qh = s_cl.qt = 0;
    s_cl.dec_reset = 0;
    s_cl.decoded = 0;
    s_cl.last_dec_us = 0;
    s_cl.stop = 0;
    pthread_mutex_lock(&s_cl.st.mu);
    { pthread_mutex_t mu = s_cl.st.mu; memset(&s_cl.st, 0, sizeof s_cl.st); s_cl.st.mu = mu; s_cl.st.latency_ms = -1; }
    pthread_mutex_unlock(&s_cl.st.mu);
    s_cl.open = 1;
    s_cl.th_dec_on = pthread_create(&s_cl.th_dec, NULL, cl_dec_main, NULL) == 0;
    s_cl.th_rx_on = pthread_create(&s_cl.th_rx, NULL, cl_rx_main, NULL) == 0;
    if (!s_cl.th_dec_on || !s_cl.th_rx_on) { CV_LOG("client: no threads\n"); cv_client_stop(); return -1; }
    CV_LOG("client: waiting for video on port %u%s%s\n", (unsigned)port, s_cl.hello ? ", hello to " : "",
           s_cl.hello ? host_addr : "");
    return 0;
#endif
}

int cv_client_start(uint16_t port) { return cv_client_start_to(port, NULL); }

void cv_client_stop(void)
{
    if (!s_cl.open) return;
    pthread_mutex_lock(&s_cl.qmu);
    s_cl.stop = 1;
    pthread_cond_broadcast(&s_cl.qcv);
    pthread_mutex_unlock(&s_cl.qmu);
    if (s_cl.th_rx_on) pthread_join(s_cl.th_rx, NULL);
    if (s_cl.th_dec_on) pthread_join(s_cl.th_dec, NULL);
    s_cl.th_rx_on = s_cl.th_dec_on = 0;
    while (s_cl.qh != s_cl.qt) { free(s_cl.q[s_cl.qh % CV_QUEUE].data); s_cl.qh++; }
    if (s_cl.slots) {
        for (unsigned i = 0; i < CV_SLOTS; i++) { free(s_cl.slots[i].buf); free(s_cl.slots[i].par); }
        free(s_cl.slots);
        s_cl.slots = NULL;
    }
    if (s_cl.sock != COOP_BAD_SOCK) coop_sock_close(s_cl.sock);
    s_cl.sock = COOP_BAD_SOCK;
    s_cl.open = 0;
    CV_LOG("client: stopped (%u frames decoded)\n", s_cl.decoded);
}

/* The newest decoded frame becomes the front buffer (valid until the next take): its index, or -1
 * when none came since the last take. */
static int cl_take(void)
{
    pthread_mutex_lock(&s_out.mu);
    if (!s_out.fresh) { pthread_mutex_unlock(&s_out.mu); return -1; }
    const int f = s_out.ready;
    s_out.ready = s_out.front;
    s_out.front = f;
    s_out.fresh = 0;
    pthread_mutex_unlock(&s_out.mu);
    { /* capture -> on screen (taken now), modular: the audio's lip-sync reference */
      const uint32_t d = (uint32_t)cv_now_us() - s_out.pts[f];
      if (!s_cl.vt_have) { s_cl.vt_ref = d; s_cl.vt_ema = 0; s_cl.vt_have = 1; }
      else {
          const int32_t rel = (int32_t)(d - s_cl.vt_ref);
          /* a stream started over (new host clock base): start over too */
          if (rel > 2000000 || rel < -2000000) { s_cl.vt_ref = d; s_cl.vt_ema = 0; }
          else s_cl.vt_ema += ((double)rel - s_cl.vt_ema) * 0.05;
      } }
    return f;
}

/* Front buffer f as RGBA (BT.601, the stream's range) into `dst` (`ds` bytes a row). */
static void out_to_rgba(int f, uint8_t* dst, int ds)
{
    const int w = s_out.w[f], h = s_out.h[f], cw = (w + 1) / 2, ch = (h + 1) / 2;
    const uint8_t* y = s_out.buf[f];
    const uint8_t* c = y + (size_t)w * h;
    if (s_out.fmt[f] == CV_OUT_NV12) yuv420_to_rgba(y, w, c, c + 1, cw * 2, 2, w, h, s_out.full[f], dst, ds);
    else                             yuv420_to_rgba(y, w, c, c + (size_t)cw * ch, cw, 1, w, h, s_out.full[f], dst, ds);
}

int cv_client_take_rgba_pts(const void** pixels, int* width, int* height, int* stride, uint32_t* pts_us)
{
    const int f = cl_take();
    if (f < 0) return 0;
    const size_t need = (size_t)s_out.w[f] * (size_t)s_out.h[f] * 4u;
    if (s_rgba_cap < need) {
        uint8_t* nb = (uint8_t*)realloc(s_rgba, need);
        if (!nb) return 0;
        s_rgba = nb;
        s_rgba_cap = need;
    }
    out_to_rgba(f, s_rgba, s_out.w[f] * 4);
    if (pixels) *pixels = s_rgba;
    if (width) *width = s_out.w[f];
    if (height) *height = s_out.h[f];
    if (stride) *stride = s_out.w[f] * 4;
    if (pts_us) *pts_us = s_out.pts[f];
    return 1;
}

int cv_present_wait(int timeout_ms)
{
    pthread_mutex_lock(&s_out.mu);
    if (!s_out.fresh && timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        ts.tv_sec += timeout_ms / 1000 + ts.tv_nsec / 1000000000L;
        ts.tv_nsec %= 1000000000L;
        while (!s_out.fresh && pthread_cond_timedwait(&s_out.cv, &s_out.mu, &ts) == 0) {}
    }
    const int fresh = s_out.fresh;
    pthread_mutex_unlock(&s_out.mu);
    return fresh;
}

void cv_client_set_aux(cv_aux_fn fn) { s_cl.aux = fn; }

int cv_client_video_transit(uint32_t* transit_us)
{
    if (!s_cl.vt_have) return 0;
    if (transit_us) *transit_us = s_cl.vt_ref + (uint32_t)(int32_t)s_cl.vt_ema;
    return 1;
}

int cv_client_take_rgba(const void** pixels, int* width, int* height, int* stride)
{
    return cv_client_take_rgba_pts(pixels, width, height, stride, NULL);
}

/* ---- statistics ---------------------------------------------------------------------------- */
void cv_get_stats(cv_stats* out) { cv_get_stats_side(s_in.open ? 1 : 0, out); }

void cv_get_stats_side(int host, cv_stats* out)
{
    memset(out, 0, sizeof *out);
    const uint64_t now = cv_now_us();
    cv_counters* c = NULL;
    if (host && s_in.open) {
        out->running = 1;
        out->is_host = 1;
        c = &s_vhost.st;
        snprintf(out->codec, sizeof out->codec, "%s", s_vhost.codec);
        out->width = s_in.w;
        out->height = s_in.h;
    } else if (!host && s_cl.open) {
        out->running = 1;
        c = &s_cl.st;
        snprintf(out->codec, sizeof out->codec, "%s", s_cl.codec);
        pthread_mutex_lock(&s_out.mu);
        out->width = s_out.w[s_out.ready];
        out->height = s_out.h[s_out.ready];
        pthread_mutex_unlock(&s_out.mu);
    } else {
        snprintf(out->codec, sizeof out->codec, "%s", s_vhost.codec[0] ? s_vhost.codec : s_cl.codec);
        out->latency_ms = -1;
        return;
    }
    pthread_mutex_lock(&c->mu);
    ctr_tick(c, now);
    out->kbps = c->kbps;
    out->loss_pct = c->loss_pct;
    out->fps = c->fps;
    if (out->is_host) {
        out->encode_ms = c->work_avg;
        out->latency_ms = s_vhost.remote_lat_ms;
        out->target_kbps = (uint32_t)s_vhost.abr.kbps;
        out->max_kbps = (uint32_t)s_vhost.abr.max_kbps;
        out->rate_changes = s_vhost.abr.decreases + s_vhost.abr.increases;
        out->queue_ms = s_vhost.abr.queue_ms;
        out->idr_deferred = s_vhost.idr_deferred;
        out->encoder_reopens = s_vhost.reopens;
    } else {
        out->decode_ms = c->work_avg;
        out->latency_ms = c->latency_ms;
        out->queue_ms = s_cl.queue_ms;
    }
    out->frames = c->frames_total;
    out->frames_lost = c->frames_lost;
    out->keyframes = c->keyframes;
    out->nacks_sent = c->nacks;
    out->resent = c->resent;
    out->fec_recovered = c->fec;
    out->stale_dropped = c->stale;
    pthread_mutex_unlock(&c->mu);
}

/* ======================================== presenter ======================================== */
#ifndef CV_NO_PRESENTER
static struct {
    SDL_Window*   win;
    SDL_Renderer* ren;
    SDL_Texture*  tex;
    int           tw, th;
    Uint32        tfmt;               /* the texture's SDL pixel format */
    int           tfull;              /* its YUV range (full: JPEG) */
    int           rgba_only;          /* the renderer took no YUV texture: RGBA converted here */
    uint8_t*      rgba;
    size_t        rgba_cap;
    int           failed;
    void        (*overlay)(void* renderer, int w, int h, void* user);
    void*         overlay_user;
    /* every 10 s (PERF_COOP.md): frames shown, the texture update, decoded -> taken */
    uint64_t      st_since, st_up_us, st_up_worst, st_wait_us, st_wait_worst;
    uint32_t      st_n;
} s_pr;

void cv_present_set_overlay(void (*fn)(void* renderer, int w, int h, void* user), void* user)
{
    s_pr.overlay = fn;
    s_pr.overlay_user = user;
}

static int pr_open(void)
{
    if (s_pr.win) return 0;
    if (s_pr.failed) return -1;
    if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) && SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        CV_LOG("presenter: SDL video: %s\n", SDL_GetError());
        s_pr.failed = 1;
        return -1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    s_pr.win = SDL_CreateWindow("inFAMOUS 2 - co-op", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!s_pr.win) { CV_LOG("presenter: no window: %s\n", SDL_GetError()); s_pr.failed = 1; return -1; }
    /* no vsync by default: the frame goes up as soon as it is decoded (PS3RECOMP_COOP_VSYNC=1) */
    const Uint32 fl = SDL_RENDERER_ACCELERATED | (env_int("PS3RECOMP_COOP_VSYNC", 0) ? SDL_RENDERER_PRESENTVSYNC : 0);
    s_pr.ren = SDL_CreateRenderer(s_pr.win, -1, fl);
    if (!s_pr.ren) s_pr.ren = SDL_CreateRenderer(s_pr.win, -1, 0);
    if (!s_pr.ren) {
        CV_LOG("presenter: no renderer: %s\n", SDL_GetError());
        SDL_DestroyWindow(s_pr.win);
        s_pr.win = NULL;
        s_pr.failed = 1;
        return -1;
    }
    SDL_RendererInfo ri;
    if (SDL_GetRendererInfo(s_pr.ren, &ri) == 0) CV_LOG("presenter: SDL renderer %s\n", ri.name);
    /* PS3RECOMP_COOP_VTEX=rgba: the old path (BT.601 -> RGBA on the CPU, RGBA texture), should a
     * renderer's YUV texture come out with the wrong colours */
    { const char* t = getenv("PS3RECOMP_COOP_VTEX");
      s_pr.rgba_only = t && !strcmp(t, "rgba"); }
    return 0;
}

#if SDL_VERSION_ATLEAST(2, 0, 16)
#  define CV_SDL_YUV 1
#endif

static int pr_texture(Uint32 fmt, int full, int w, int h)
{
    if (s_pr.tex && s_pr.tw == w && s_pr.th == h && s_pr.tfmt == fmt && s_pr.tfull == full) return 0;
    if (s_pr.tex) SDL_DestroyTexture(s_pr.tex);
#ifdef CV_SDL_YUV
    /* SDL's automatic mode takes BT.709 above 576 lines; the host encodes BT.601 */
    if (fmt != SDL_PIXELFORMAT_RGBA32)
        SDL_SetYUVConversionMode(full ? SDL_YUV_CONVERSION_JPEG : SDL_YUV_CONVERSION_BT601);
#endif
    s_pr.tex = SDL_CreateTexture(s_pr.ren, fmt, SDL_TEXTUREACCESS_STREAMING, w, h);
    s_pr.tw = s_pr.tex ? w : 0;
    s_pr.th = s_pr.tex ? h : 0;
    s_pr.tfmt = fmt;
    s_pr.tfull = full;
    return s_pr.tex ? 0 : -1;
}

/* Front buffer f into the texture: the planes as they are (the renderer converts on the GPU), or
 * RGBA converted here when the renderer has no YUV texture. */
static void pr_upload(int f)
{
    const int w = s_out.w[f], h = s_out.h[f], cw = (w + 1) / 2, ch = (h + 1) / 2;
    const uint8_t* y = s_out.buf[f];
    const uint8_t* c = y + (size_t)w * h;
#ifdef CV_SDL_YUV
    if (!s_pr.rgba_only && !(w & 1) && !(h & 1)) {
        const int nv12 = s_out.fmt[f] == CV_OUT_NV12;
        int r = pr_texture(nv12 ? SDL_PIXELFORMAT_NV12 : SDL_PIXELFORMAT_IYUV, s_out.full[f], w, h);
        if (!r) r = nv12 ? SDL_UpdateNVTexture(s_pr.tex, NULL, y, w, c, cw * 2)
                         : SDL_UpdateYUVTexture(s_pr.tex, NULL, y, w, c, cw, c + (size_t)cw * ch, cw);
        if (!r) return;
        CV_LOG("presenter: no %s texture (%s): RGBA converted on the CPU\n", nv12 ? "NV12" : "IYUV", SDL_GetError());
        s_pr.rgba_only = 1;
    }
#else
    (void)cw; (void)ch; (void)y; (void)c;
#endif
    const size_t need = (size_t)w * h * 4u;
    if (s_pr.rgba_cap < need) {
        uint8_t* nb = (uint8_t*)realloc(s_pr.rgba, need);
        if (!nb) return;
        s_pr.rgba = nb;
        s_pr.rgba_cap = need;
    }
    out_to_rgba(f, s_pr.rgba, w * 4);
    if (!pr_texture(SDL_PIXELFORMAT_RGBA32, 0, w, h)) SDL_UpdateTexture(s_pr.tex, NULL, s_pr.rgba, w * 4);
}

int cv_present_frame(void)
{
    if (pr_open()) return -1;
    const int f = cl_take();
    const int fresh = f >= 0;
    if (fresh) {
        const uint64_t t0 = cv_now_us();
        pr_upload(f);
        const uint64_t t1 = cv_now_us();
        const uint64_t up = t1 - t0, wait = t0 - s_out.done_us[f];
        s_pr.st_n++;
        s_pr.st_up_us += up;
        if (up > s_pr.st_up_worst) s_pr.st_up_worst = up;
        s_pr.st_wait_us += wait;
        if (wait > s_pr.st_wait_worst) s_pr.st_wait_worst = wait;
        if (!s_pr.st_since) s_pr.st_since = t1;
        if (t1 - s_pr.st_since >= 10000000u) {
            pthread_mutex_lock(&s_out.mu);
            const uint32_t dn = s_out.dec_n, dd = s_out.dec_dropped;
            const uint64_t du = s_out.dec_us, dw = s_out.dec_worst;
            s_out.dec_n = s_out.dec_dropped = 0;
            s_out.dec_us = s_out.dec_worst = 0;
            pthread_mutex_unlock(&s_out.mu);
            CV_LOG("client/10s: %u decoded by %s in %.2f ms (worst %.1f), %u shown (%u replaced before), "
                   "decoded->taken %.2f ms (worst %.1f), texture %s %.2f ms (worst %.1f)\n",
                   dn, s_cl.codec, dn ? (double)du / 1000.0 / dn : 0.0, dw / 1000.0, s_pr.st_n, dd,
                   (double)s_pr.st_wait_us / 1000.0 / s_pr.st_n, s_pr.st_wait_worst / 1000.0,
                   s_pr.rgba_only ? "RGBA (CPU conversion)" : "YUV", (double)s_pr.st_up_us / 1000.0 / s_pr.st_n,
                   s_pr.st_up_worst / 1000.0);
            s_pr.st_since = t1;
            s_pr.st_n = 0;
            s_pr.st_up_us = s_pr.st_up_worst = s_pr.st_wait_us = s_pr.st_wait_worst = 0;
        }
    }
    int ow = 0, oh = 0;
    SDL_GetRendererOutputSize(s_pr.ren, &ow, &oh);
    SDL_SetRenderDrawColor(s_pr.ren, 0, 0, 0, 255);
    SDL_RenderClear(s_pr.ren);
    if (s_pr.tex && ow > 0 && oh > 0) {
        SDL_Rect d = { 0, 0, ow, oh };
        if ((long long)ow * s_pr.th > (long long)oh * s_pr.tw) d.w = (int)((long long)oh * s_pr.tw / s_pr.th);
        else                                                   d.h = (int)((long long)ow * s_pr.th / s_pr.tw);
        d.x = (ow - d.w) / 2;
        d.y = (oh - d.h) / 2;
        SDL_RenderCopy(s_pr.ren, s_pr.tex, NULL, &d);
    }
    if (s_pr.overlay) s_pr.overlay(s_pr.ren, ow, oh, s_pr.overlay_user);
    SDL_RenderPresent(s_pr.ren);
    return fresh ? 1 : 0;
}

void cv_present_close(void)
{
    if (s_pr.tex) SDL_DestroyTexture(s_pr.tex);
    if (s_pr.ren) SDL_DestroyRenderer(s_pr.ren);
    if (s_pr.win) SDL_DestroyWindow(s_pr.win);
    s_pr.tex = NULL;
    s_pr.ren = NULL;
    s_pr.win = NULL;
    s_pr.tw = s_pr.th = 0;
}

void* cv_present_window(void) { return s_pr.win; }
#else
void cv_present_set_overlay(void (*fn)(void* renderer, int w, int h, void* user), void* user) { (void)fn; (void)user; }
int cv_present_frame(void) { return -1; }
void cv_present_close(void) {}
void* cv_present_window(void) { return NULL; }
#endif
