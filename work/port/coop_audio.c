/* coop_audio.c - see coop_audio.h and docs/coop/REMOTE_AUDIO.md. C gnu11; Linux, Windows
 * (MinGW-w64), macOS. COOP_HAVE_OPUS: libopus (pkg-config opus). CA_NO_DEVICE: no SDL.
 * The host's mix comes from the toolkit's audio_tap.h when the build has it (the game). */
#include "coop_compat.h"   /* first: winsock2.h before anything pulls in windows.h */
#include "coop_audio.h"
#include "coop_video.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef COOP_HAVE_OPUS
#  include <opus.h>
#endif
#ifndef CA_NO_DEVICE
#  include <SDL2/SDL.h>
#endif
#if !defined(CA_NO_TAP) && defined(__has_include)
#  if __has_include("audio_tap.h")
#    include "audio_tap.h"
#    define CA_HAVE_TAP 1
#  endif
#endif

#define CA_LOG(...) do { fprintf(stderr, "[coop audio] " __VA_ARGS__); } while (0)

#ifdef COOP_HAVE_OPUS
#  define CA_MAYBE_UNUSED
#else
#  define CA_MAYBE_UNUSED __attribute__((unused))
#endif

CA_MAYBE_UNUSED static uint64_t ca_now_us(void) { return coop_mono_ns() / 1000u; }
CA_MAYBE_UNUSED static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
CA_MAYBE_UNUSED static void put32(uint8_t* p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }
CA_MAYBE_UNUSED static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
CA_MAYBE_UNUSED static uint32_t get32(const uint8_t* p) { return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16); }

#define CA_MAX_OPUS   ((CV_DGRAM - CA_HDR) / 2)   /* primary + redundant fit one datagram */
#define HOST_RING     9600u                       /* 200 ms of mix waiting for the encoder */
#define CL_RING       48000u                      /* 1 s of decoded sound */
#define CL_PEND       12                          /* frames held for reordering */

/* ---- a 1 s rate window ------------------------------------------------------------------- */
typedef struct { uint64_t t0, bytes; uint32_t kbps; } ca_rate;
CA_MAYBE_UNUSED static void rate_add(ca_rate* r, size_t n, uint64_t now)
{
    if (!r->t0) r->t0 = now;
    r->bytes += n + 28u;
    if (now - r->t0 >= 1000000u) {
        r->kbps = (uint32_t)(r->bytes * 8000u / (now - r->t0));
        r->bytes = 0;
        r->t0 = now;
    }
}

/* ========================================== host =========================================== */
static struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    int             open, stop, th_on;
    pthread_t       th;
    float*          ring;             /* HOST_RING stereo frames */
    uint64_t        w, r;             /* frames written / encoded, ever */
    uint64_t        w_us;             /* when the newest frames were mixed */
#ifdef COOP_HAVE_OPUS
    OpusEncoder*    enc;
#endif
    uint32_t        seq;
    uint8_t         prev[CA_MAX_OPUS];
    int             prev_n;
    void          (*sink)(const uint8_t* p, size_t n, uint64_t now_us);
    int             sync;
    ca_rate         rate;
    uint32_t        packets, overflow;
} s_h = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

void ca_test_host_sink(void (*fn)(const uint8_t* p, size_t n, uint64_t now_us), int sync)
{
    s_h.sink = fn;
    s_h.sync = sync;
}

/* Encode and send one frame if one is waiting. Under mu on entry; drops it around the encode. */
CA_MAYBE_UNUSED static int host_encode_one_locked(void)
{
#ifdef COOP_HAVE_OPUS
    if (!s_h.open || s_h.w - s_h.r < CA_FRAME) return 0;
    float pcm[CA_FRAME * 2];
    for (unsigned i = 0; i < CA_FRAME; i++) {
        const unsigned k = (unsigned)((s_h.r + i) % HOST_RING);
        pcm[2 * i] = s_h.ring[2 * k];
        pcm[2 * i + 1] = s_h.ring[2 * k + 1];
    }
    /* when its first sample was mixed: the newest write's time, minus what came after it */
    const uint32_t pts = (uint32_t)(s_h.w_us - (s_h.w - s_h.r) * 1000000u / CA_RATE);
    s_h.r += CA_FRAME;
    const uint32_t seq = s_h.seq++;
    const uint64_t w_us = s_h.w_us;
    OpusEncoder* enc = s_h.enc;
    pthread_mutex_unlock(&s_h.mu);

    uint8_t pkt[CV_DGRAM];
    const int n = opus_encode_float(enc, pcm, CA_FRAME, pkt + CA_HDR, CA_MAX_OPUS);
    if (n > 0) {
        put16(pkt, CV_MAGIC);
        pkt[2] = CV_T_AUDIO;
        pkt[3] = s_h.prev_n > 0 ? 1 : 0;
        put32(pkt + 4, seq);
        put32(pkt + 8, pts);
        put16(pkt + 12, CA_FRAME);
        put16(pkt + 14, (uint16_t)n);
        put16(pkt + 16, (uint16_t)(s_h.prev_n > 0 ? s_h.prev_n : 0));
        put16(pkt + 18, 0);
        size_t len = CA_HDR + (size_t)n;
        if (s_h.prev_n > 0) { memcpy(pkt + len, s_h.prev, (size_t)s_h.prev_n); len += (size_t)s_h.prev_n; }
        memcpy(s_h.prev, pkt + CA_HDR, (size_t)n);
        s_h.prev_n = n;
        const uint64_t now = s_h.sync ? w_us : ca_now_us();   /* sync: the caller's clock */
        if (s_h.sink) s_h.sink(pkt, len, now);
        else cv_host_send_aux(pkt, len);
        pthread_mutex_lock(&s_h.mu);
        rate_add(&s_h.rate, len, now);
        s_h.packets++;
    } else {
        pthread_mutex_lock(&s_h.mu);
    }
    return 1;
#else
    return 0;
#endif
}

CA_MAYBE_UNUSED static void* host_main(void* arg)
{
    (void)arg;
    pthread_mutex_lock(&s_h.mu);
    while (!s_h.stop) {
        if (!host_encode_one_locked()) pthread_cond_wait(&s_h.cv, &s_h.mu);
    }
    pthread_mutex_unlock(&s_h.mu);
    return NULL;
}

void ca_host_submit(const float* stereo, unsigned frames, uint64_t now_us)
{
    if (!s_h.open || !stereo || !frames) return;   /* racy peek: cheap when off */
    pthread_mutex_lock(&s_h.mu);
    if (!s_h.open) { pthread_mutex_unlock(&s_h.mu); return; }
    for (unsigned i = 0; i < frames; i++) {
        const unsigned k = (unsigned)((s_h.w + i) % HOST_RING);
        s_h.ring[2 * k] = stereo[2 * i];
        s_h.ring[2 * k + 1] = stereo[2 * i + 1];
    }
    s_h.w += frames;
    s_h.w_us = now_us;
    if (s_h.w - s_h.r > HOST_RING) {   /* the encoder fell 200 ms behind: the oldest goes */
        s_h.r = s_h.w - HOST_RING + (HOST_RING % CA_FRAME);
        s_h.overflow++;
    }
    if (s_h.sync) { while (host_encode_one_locked()) {} }
    else pthread_cond_signal(&s_h.cv);
    pthread_mutex_unlock(&s_h.mu);
}

#ifdef CA_HAVE_TAP
static void host_tap(void* user, const float* stereo, unsigned frames)
{
    (void)user;
    ca_host_submit(stereo, frames, ca_now_us());
}
#endif

void ca_host_start(void)
{
#ifndef COOP_HAVE_OPUS
    static int said;
    if (!said++) CA_LOG("built without libopus: the friend gets no sound. Install opus-devel (pkg-config opus) and rebuild\n");
#else
    if (s_h.open) return;
    int err = 0;
    OpusEncoder* enc = opus_encoder_create(CA_RATE, 2, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    if (!enc || err != OPUS_OK) { CA_LOG("host: no Opus encoder (%d)\n", err); return; }
    const char* b = getenv("PS3RECOMP_COOP_ABPS");
    int bps = b && atoi(b) >= 16000 && atoi(b) <= 256000 ? atoi(b) : 96000;
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(bps));
    opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(5));
    opus_encoder_ctl(enc, OPUS_SET_VBR(1));
    opus_encoder_ctl(enc, OPUS_SET_VBR_CONSTRAINT(1));
    opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
    float* ring = (float*)calloc(HOST_RING * 2, sizeof(float));
    if (!ring) { opus_encoder_destroy(enc); return; }
    pthread_mutex_lock(&s_h.mu);
    s_h.enc = enc;
    s_h.ring = ring;
    s_h.w = s_h.r = 0;
    s_h.w_us = ca_now_us();
    s_h.seq = (uint32_t)(ca_now_us() * 2654435761u);   /* a restart reads as a new stream */
    s_h.prev_n = 0;
    s_h.packets = s_h.overflow = 0;
    memset(&s_h.rate, 0, sizeof s_h.rate);
    s_h.stop = 0;
    s_h.open = 1;
    pthread_mutex_unlock(&s_h.mu);
    s_h.th_on = !s_h.sync && pthread_create(&s_h.th, NULL, host_main, NULL) == 0;
#ifdef CA_HAVE_TAP
    cellAudio_set_tap(host_tap, NULL);
    CA_LOG("host: the game's mix to the friend, Opus %d kbps, 10 ms frames, each sent twice\n", bps / 1000);
#else
    CA_LOG("host: Opus %d kbps ready, but this build has no audio tap (audio_tap.h): only ca_host_submit feeds it\n", bps / 1000);
#endif
#endif
}

void ca_host_stop(void)
{
#ifdef CA_HAVE_TAP
    cellAudio_set_tap(NULL, NULL);
#endif
    pthread_mutex_lock(&s_h.mu);
    const int was = s_h.open;
    s_h.open = 0;
    s_h.stop = 1;
    pthread_cond_broadcast(&s_h.cv);
    pthread_mutex_unlock(&s_h.mu);
    if (s_h.th_on) pthread_join(s_h.th, NULL);
    s_h.th_on = 0;
    pthread_mutex_lock(&s_h.mu);
#ifdef COOP_HAVE_OPUS
    if (s_h.enc) opus_encoder_destroy(s_h.enc);
    s_h.enc = NULL;
#endif
    free(s_h.ring);
    s_h.ring = NULL;
    pthread_mutex_unlock(&s_h.mu);
    if (was) CA_LOG("host: stopped (%u packets, %u overflows)\n", s_h.packets, s_h.overflow);
}

/* ========================================= client ========================================== */
static struct {
    pthread_mutex_t mu;
    int             open;
#ifdef COOP_HAVE_OPUS
    OpusDecoder*    dec;
#endif
    int             have_seq;
    uint32_t        next_seq;
    float*          ring;             /* CL_RING stereo frames */
    uint64_t        w, r;
    double          frac;             /* the read position between r and r + 1 */
    int             playing;
    /* arrival: transit = (uint32)arrival - capture, relative to the first one's */
    int             have_tr;
    uint32_t        tr_ref;
    double          tr_prev, tr_ema, jitter_us;
    int             target_frames, dev_ms, dev_ms_test;
    int             drift_ms, have_drift;
    float           volume;
    int             mute;
    int           (*vclock)(uint32_t* transit_us);
    ca_rate         rate;
    uint32_t        packets, lost, recovered, concealed, late, underruns, dropped_frames;
    /* frames that came early (a later seq before an earlier one): held a few ms for the gap */
    struct { int used; uint32_t seq; uint64_t at; uint16_t plen, rlen; uint8_t d[CV_DGRAM]; } pend[CL_PEND];
    int             npend;
    int             plc_run;          /* frames concealed in a row by the device's side */
#ifndef CA_NO_DEVICE
    SDL_AudioDeviceID dev;
#endif
} s_c = { .mu = PTHREAD_MUTEX_INITIALIZER, .volume = 1.0f, .dev_ms_test = -1, .drift_ms = INT32_MIN };

void ca_set_video_clock(int (*fn)(uint32_t* transit_us)) { s_c.vclock = fn; }
void ca_test_set_device_ms(int ms) { s_c.dev_ms_test = ms; }
void ca_client_set_volume(float v) { s_c.volume = v < 0 ? 0 : v > 1 ? 1 : v; }
void ca_client_set_mute(int on) { s_c.mute = on != 0; }
float ca_client_volume(void) { return s_c.volume; }
int ca_client_muted(void) { return s_c.mute; }

CA_MAYBE_UNUSED static void ring_put_locked(const float* pcm, int frames)
{
    for (int i = 0; i < frames; i++) {
        const unsigned k = (unsigned)((s_c.w + (uint64_t)i) % CL_RING);
        s_c.ring[2 * k] = pcm[2 * i];
        s_c.ring[2 * k + 1] = pcm[2 * i + 1];
    }
    s_c.w += (uint64_t)frames;
    if (s_c.w - s_c.r > CL_RING - 2) { s_c.r = s_c.w - (CL_RING - 2); s_c.frac = 0; }
}

#ifdef COOP_HAVE_OPUS
/* one frame into the ring: the packet, or Opus's concealment when data is NULL */
static void decode_locked(const uint8_t* data, int len)
{
    float pcm[CA_FRAME * 2 * 2];
    const int n = opus_decode_float(s_c.dec, data, data ? len : 0, pcm, CA_FRAME, 0);
    if (n > 0) ring_put_locked(pcm, n);
}
#endif

/* how deep the jitter buffer should be, from the arrival jitter and the picture's delay */
CA_MAYBE_UNUSED static void retarget_locked(void)
{
    int ms = (int)(3.0 * s_c.jitter_us / 1000.0) + 10;
    ms = ms < 20 ? 20 : ms > 150 ? 150 : ms;
    uint32_t vt;
    if (s_c.vclock && s_c.have_tr && s_c.vclock(&vt)) {
        /* sound of host time t is heard at t + transit + depth + device; the picture of t is on
         * screen at t + vt: the depth that lines them up */
        const double v_rel = (double)(int32_t)(vt - s_c.tr_ref);
        const int need = (int)((v_rel - s_c.tr_ema) / 1000.0) - s_c.dev_ms;
        if (need > ms) ms = need > 300 ? 300 : need;
    }
    s_c.target_frames = ms * (CA_RATE / 1000);
}

#ifdef COOP_HAVE_OPUS
/* one pending frame (index i) into the decoder and out of the reorder buffer */
static void pend_take_locked(int i)
{
    decode_locked(s_c.pend[i].d, s_c.pend[i].plen);
    s_c.pend[i].used = 0;
    s_c.npend--;
    s_c.next_seq = s_c.pend[i].seq + 1;
    s_c.plc_run = 0;
}

/* decode what can be decoded: in order; past a hole once the frame after it carries the hole's
 * copy, or it has waited longer than reordering ever takes, or force */
static void release_locked(uint64_t now, int force)
{
    while (s_c.npend) {
        int lo = -1;
        for (int i = 0; i < CL_PEND; i++) {
            if (!s_c.pend[i].used) continue;
            if ((int32_t)(s_c.pend[i].seq - s_c.next_seq) < 0) { s_c.pend[i].used = 0; s_c.npend--; s_c.late++; continue; }
            if (lo < 0 || (int32_t)(s_c.pend[i].seq - s_c.pend[lo].seq) < 0) lo = i;
        }
        if (lo < 0) break;
        const uint32_t gap = s_c.pend[lo].seq - s_c.next_seq;
        if (gap == 0) { pend_take_locked(lo); continue; }
        const uint8_t* red = s_c.pend[lo].rlen ? s_c.pend[lo].d + s_c.pend[lo].plen : NULL;
        double wait_us = 2.0 * s_c.jitter_us;
        wait_us = wait_us < 2000.0 ? 2000.0 : wait_us > 30000.0 ? 30000.0 : wait_us;
        const int due = force || s_c.npend >= CL_PEND - 1 || (double)(now - s_c.pend[lo].at) > wait_us;
        if (gap == 1 && red) {
            /* the hole is in this frame's copy: no need to wait for the original */
            s_c.lost++;
            s_c.recovered++;
            decode_locked(red, s_c.pend[lo].rlen);
            s_c.next_seq++;
            pend_take_locked(lo);
            continue;
        }
        if (!due) break;
        /* the frames that never came: concealment for up to three (more is an outage: the
         * device's side re-buffers), then the copy of the one just before */
        s_c.lost += gap;
        const uint32_t conceal = gap - (red ? 1u : 0u);
        for (uint32_t c = 0; c < conceal && c < 3; c++) { decode_locked(NULL, 0); s_c.concealed++; }
        if (red) { decode_locked(red, s_c.pend[lo].rlen); s_c.recovered++; }
        pend_take_locked(lo);
    }
}
#endif

void ca_client_on_packet(const uint8_t* p, long n, uint64_t now_us)
{
#ifndef COOP_HAVE_OPUS
    (void)p; (void)n; (void)now_us;
#else
    if (n < CA_HDR || n > CV_DGRAM || get16(p) != CV_MAGIC || p[2] != CV_T_AUDIO) return;
    const uint32_t seq = get32(p + 4), pts = get32(p + 8);
    const int plen = get16(p + 14), rlen = (p[3] & 1) ? get16(p + 16) : 0;
    if (plen <= 0 || CA_HDR + plen + rlen > n) return;
    pthread_mutex_lock(&s_c.mu);
    if (!s_c.open || !s_c.dec) { pthread_mutex_unlock(&s_c.mu); return; }
    rate_add(&s_c.rate, (size_t)n, now_us);
    s_c.packets++;

    /* jitter (RFC 3550's running mean of transit differences) and the mean transit */
    const uint32_t tr = (uint32_t)now_us - pts;
    if (!s_c.have_tr) { s_c.have_tr = 1; s_c.tr_ref = tr; s_c.tr_prev = 0; s_c.tr_ema = 0; s_c.jitter_us = 0; }
    double rel = (double)(int32_t)(tr - s_c.tr_ref);
    if (rel > 5e6 || rel < -5e6) { s_c.tr_ref = tr; rel = 0; s_c.tr_prev = 0; s_c.tr_ema = 0; }   /* another clock */
    const double d = fabs(rel - s_c.tr_prev);
    s_c.tr_prev = rel;
    s_c.jitter_us += (d - s_c.jitter_us) / 16.0;
    s_c.tr_ema += (rel - s_c.tr_ema) * 0.05;

    if (!s_c.have_seq) { s_c.have_seq = 1; s_c.next_seq = seq; }
    const int32_t ahead = (int32_t)(seq - s_c.next_seq);
    if (ahead > 100 || ahead < -100) {   /* the host started over */
        opus_decoder_ctl(s_c.dec, OPUS_RESET_STATE);
        for (int i = 0; i < CL_PEND; i++) s_c.pend[i].used = 0;
        s_c.npend = 0;
        s_c.next_seq = seq;
    } else if (ahead < 0) {
        s_c.late++;   /* already concealed */
        pthread_mutex_unlock(&s_c.mu);
        return;
    }
    int dup = 0, slot = -1;
    for (int i = 0; i < CL_PEND; i++) {
        if (s_c.pend[i].used && s_c.pend[i].seq == seq) dup = 1;
        if (!s_c.pend[i].used && slot < 0) slot = i;
    }
    if (!dup) {
        if (slot < 0) { release_locked(now_us, 1); for (int i = 0; i < CL_PEND && slot < 0; i++) if (!s_c.pend[i].used) slot = i; }
        if (slot >= 0) {
            s_c.pend[slot].used = 1;
            s_c.pend[slot].seq = seq;
            s_c.pend[slot].at = now_us;
            s_c.pend[slot].plen = (uint16_t)plen;
            s_c.pend[slot].rlen = (uint16_t)rlen;
            memcpy(s_c.pend[slot].d, p + CA_HDR, (size_t)(plen + rlen));
            s_c.npend++;
        }
    }
    release_locked(now_us, 0);
    retarget_locked();
    pthread_mutex_unlock(&s_c.mu);
#endif
}

int ca_client_pull(float* out, int frames, uint64_t now_us)
{
    memset(out, 0, sizeof(float) * 2u * (size_t)frames);
    pthread_mutex_lock(&s_c.mu);
    if (!s_c.open || !s_c.ring || !s_c.target_frames) { pthread_mutex_unlock(&s_c.mu); return 0; }
#ifdef COOP_HAVE_OPUS
    release_locked(now_us, 0);
    /* about to run dry while playing: what is held goes now, then up to 20 ms of concealment
     * (a late or lost frame); past that it is an outage and the buffer starts over */
    if (s_c.playing && (int64_t)(s_c.w - s_c.r) < frames + 2) {
        release_locked(now_us, 1);
        while ((int64_t)(s_c.w - s_c.r) < frames + 2 && s_c.plc_run < 2 && s_c.dec) {
            decode_locked(NULL, 0);
            s_c.concealed++;
            s_c.lost++;
            s_c.next_seq++;   /* that frame, if it comes after all, is late */
            s_c.plc_run++;
        }
    }
#else
    (void)now_us;
#endif
    int64_t avail = (int64_t)(s_c.w - s_c.r);
    if (!s_c.playing) {
        if (avail < s_c.target_frames) { pthread_mutex_unlock(&s_c.mu); return 0; }
        s_c.playing = 1;
        s_c.frac = 0;
    }
    /* far too much (a burst after a stall): straight back near the depth */
    const int64_t excess0 = avail - s_c.target_frames;
    if (excess0 > 80 * (CA_RATE / 1000)) {
        const int64_t drop = excess0 - 10 * (CA_RATE / 1000);
        s_c.r += (uint64_t)drop;
        s_c.dropped_frames += (uint32_t)drop;
        avail -= drop;
    }
    /* then a gentle pull towards it: up to 2% faster or slower, linear interpolation */
    double ratio = 1.0 + (double)(avail - s_c.target_frames) / (double)CA_RATE * 2.0;
    ratio = ratio < 0.98 ? 0.98 : ratio > 1.02 ? 1.02 : ratio;
    const float g = s_c.mute ? 0.0f : s_c.volume;
    int i = 0;
    for (; i < frames; i++) {
        if (s_c.r + 1 >= s_c.w) { s_c.underruns++; s_c.playing = 0; break; }
        const unsigned a = (unsigned)(s_c.r % CL_RING), b = (unsigned)((s_c.r + 1) % CL_RING);
        const float t = (float)s_c.frac;
        out[2 * i]     = g * (s_c.ring[2 * a]     + (s_c.ring[2 * b]     - s_c.ring[2 * a])     * t);
        out[2 * i + 1] = g * (s_c.ring[2 * a + 1] + (s_c.ring[2 * b + 1] - s_c.ring[2 * a + 1]) * t);
        s_c.frac += ratio;
        while (s_c.frac >= 1.0) { s_c.r++; s_c.frac -= 1.0; }
    }
    /* sound vs picture, for the overlay and the tests */
    uint32_t vt;
    if (s_c.vclock && s_c.have_tr && s_c.vclock(&vt)) {
        const double v_rel = (double)(int32_t)(vt - s_c.tr_ref);
        const double level_us = (double)(s_c.w - s_c.r) * 1e6 / CA_RATE;
        s_c.drift_ms = (int)((s_c.tr_ema + level_us - v_rel) / 1000.0) + s_c.dev_ms;
        s_c.have_drift = 1;
    }
    pthread_mutex_unlock(&s_c.mu);
    return i;
}

#ifndef CA_NO_DEVICE
CA_MAYBE_UNUSED static void sdl_cb(void* user, Uint8* stream, int len)
{
    (void)user;
    ca_client_pull((float*)(void*)stream, len / (int)(2 * sizeof(float)), ca_now_us());
}
#endif

CA_MAYBE_UNUSED static void cv_aux(const uint8_t* p, long n, uint64_t now_us) { ca_client_on_packet(p, n, now_us); }

int ca_client_start(void) { return ca_client_start_ex(1); }

int ca_client_start_ex(int open_device)
{
    if (s_c.open) ca_client_stop();
#ifndef COOP_HAVE_OPUS
    (void)open_device;
    static int said;
    if (!said++) CA_LOG("built without libopus: the host's sound cannot be played here\n");
    return -1;
#else
    int err = 0;
    OpusDecoder* dec = opus_decoder_create(CA_RATE, 2, &err);
    float* ring = (float*)calloc(CL_RING * 2, sizeof(float));
    if (!dec || err != OPUS_OK || !ring) {
        CA_LOG("client: no Opus decoder (%d)\n", err);
        if (dec) opus_decoder_destroy(dec);
        free(ring);
        return -1;
    }
    pthread_mutex_lock(&s_c.mu);
    s_c.dec = dec;
    s_c.ring = ring;
    s_c.w = s_c.r = 0;
    s_c.frac = 0;
    s_c.playing = 0;
    s_c.have_seq = 0;
    s_c.have_tr = 0;
    s_c.jitter_us = 0;
    s_c.target_frames = 0;
    s_c.drift_ms = INT32_MIN;
    s_c.have_drift = 0;
    s_c.packets = s_c.lost = s_c.recovered = s_c.concealed = s_c.late = s_c.underruns = s_c.dropped_frames = 0;
    memset(s_c.pend, 0, sizeof s_c.pend);
    s_c.npend = 0;
    s_c.plc_run = 0;
    memset(&s_c.rate, 0, sizeof s_c.rate);
    s_c.dev_ms = s_c.dev_ms_test >= 0 ? s_c.dev_ms_test : 10;
    s_c.open = 1;
    pthread_mutex_unlock(&s_c.mu);
#ifndef CA_NO_DEVICE
    if (open_device) {
        if (!(SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            CA_LOG("client: SDL audio: %s (no sound)\n", SDL_GetError());
        } else {
            SDL_AudioSpec want, have;
            memset(&want, 0, sizeof want);
            want.freq = CA_RATE;
            want.format = AUDIO_F32SYS;
            want.channels = 2;
            want.samples = 256;
            want.callback = sdl_cb;
            s_c.dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
            if (!s_c.dev) CA_LOG("client: no audio device: %s\n", SDL_GetError());
            else {
                /* the device's two buffers: what it plays plus what it holds */
                if (s_c.dev_ms_test < 0) s_c.dev_ms = (int)(have.samples * 2u * 1000u / (unsigned)have.freq);
                SDL_PauseAudioDevice(s_c.dev, 0);
                CA_LOG("client: playing on %s, %d Hz, %u-frame buffers (~%d ms)\n",
                       SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?", have.freq,
                       (unsigned)have.samples, s_c.dev_ms);
            }
        }
    }
#else
    (void)open_device;
#endif
    cv_client_set_aux(cv_aux);
    return 0;
#endif
}

void ca_client_stop(void)
{
    cv_client_set_aux(NULL);
#ifndef CA_NO_DEVICE
    if (s_c.dev) { SDL_CloseAudioDevice(s_c.dev); s_c.dev = 0; }
#endif
    pthread_mutex_lock(&s_c.mu);
    const int was = s_c.open;
    s_c.open = 0;
#ifdef COOP_HAVE_OPUS
    if (s_c.dec) opus_decoder_destroy(s_c.dec);
    s_c.dec = NULL;
#endif
    free(s_c.ring);
    s_c.ring = NULL;
    pthread_mutex_unlock(&s_c.mu);
    if (was) CA_LOG("client: stopped (%u packets, %u lost: %u from the copy, %u concealed; %u underruns, %u ms dropped)\n",
                    s_c.packets, s_c.lost, s_c.recovered, s_c.concealed, s_c.underruns,
                    s_c.dropped_frames / (CA_RATE / 1000));
}

/* ---- statistics ---------------------------------------------------------------------------- */
void ca_get_stats(ca_stats* out) { ca_get_stats_side(s_h.open ? 1 : 0, out); }

void ca_get_stats_side(int host, ca_stats* out)
{
    memset(out, 0, sizeof *out);
#ifdef COOP_HAVE_OPUS
    out->have_opus = 1;
#endif
    out->drift_ms = INT32_MIN;
    out->volume = s_c.volume;
    out->muted = s_c.mute;
    if (host) {
        pthread_mutex_lock(&s_h.mu);
        out->running = s_h.open;
        out->is_host = 1;
        out->kbps = s_h.rate.kbps;
        out->packets = s_h.packets;
        pthread_mutex_unlock(&s_h.mu);
        return;
    }
    pthread_mutex_lock(&s_c.mu);
    out->running = s_c.open;
    out->kbps = s_c.rate.kbps;
    out->packets = s_c.packets;
    out->lost = s_c.lost;
    out->recovered = s_c.recovered;
    out->concealed = s_c.concealed;
    out->late = s_c.late;
    out->underruns = s_c.underruns;
    out->dropped_ms = s_c.dropped_frames / (CA_RATE / 1000);
    out->buffer_ms = (int)((s_c.w - s_c.r) * 1000u / CA_RATE);
    out->target_ms = s_c.target_frames / (CA_RATE / 1000);
    out->jitter_ms = (int)(s_c.jitter_us / 1000.0);
    out->device_ms = s_c.dev_ms;
    if (s_c.have_drift) out->drift_ms = s_c.drift_ms;
    pthread_mutex_unlock(&s_c.mu);
}
