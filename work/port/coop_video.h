/* coop_video.h - the video half of online co-op in the host's world (coop_remote.h is the
 * contract the session uses; this header adds what the loopback test and coop.c need).
 * docs/coop/REMOTE_VIDEO.md. */
#pragma once
#include <stddef.h>
#include "coop_remote.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Wire format (little-endian), every datagram <= CV_DGRAM bytes:
 *   +0  u16 magic 'CV' (0x5643)    +2 u8 type    +3 u8 flags (bit0 keyframe, bit1 resent)
 *   VIDEO / PARITY: +4 u32 frame id, +8 u16 index (data: fragment; parity: group),
 *                   +10 u16 data fragments, +12 u32 frame bytes, +16 u32 capture time (host us,
 *                   wraps), +20 u8 FEC group (0 none), +21 u24 when this datagram left, in 10 us
 *                   after the capture time (the client's one-way delay), +24 payload (<= CV_PAYLOAD)
 *   NACK:   +4 u32 frame id, +8 u16 count (0xFFFF: the whole frame), +10 u16 index...
 *   KEYREQ: +4 u32 the frame the client is stuck at
 *   REPORT (every CV_REPORT_MS):
 *           +4 u32 loss (1/10000, last 5 s), +8 u32 received kbps (last 1 s), +12 u32 frames
 *           decoded, +16 u32 capture time of the last decoded frame, +20 u32 us since it was
 *           decoded; since the previous report: +24 u32 datagrams expected, +28 u32 of them that
 *           came the first time, +32 u32 bytes received, +36 u16 queueing delay (ms: one-way
 *           delay over its 10 s minimum, mean), +38 u16 the interval (ms), +40 u32 the host send
 *           time of the newest datagram (us, from +16 and +21), +44 u32 us since it arrived
 *   HELLO:  nothing (opens the client's NAT towards the host)
 *   AUDIO:  coop_audio.h's packet; the video only carries it (cv_host_send_aux, cv_client_set_aux) */
#define CV_MAGIC   0x5643u
#define CV_DGRAM   1200
#define CV_HDR     24
#define CV_PAYLOAD (CV_DGRAM - CV_HDR)
#define CV_REPORT_BYTES 48
#define CV_REPORT_MS    100
enum { CV_T_VIDEO = 1, CV_T_PARITY = 2, CV_T_NACK = 3, CV_T_KEYREQ = 4, CV_T_REPORT = 5, CV_T_HELLO = 6,
       CV_T_AUDIO = 7 };
enum { CV_F_KEY = 1, CV_F_RESENT = 2 };

/* Monotonic microseconds, the clock capture times are on. */
uint64_t cv_now_us(void);
/* As cv_client_take_rgba, with the frame's capture time (host clock, us; low 32 bits). */
int  cv_client_take_rgba_pts(const void** pixels, int* width, int* height, int* stride, uint32_t* pts_us);

/* cv_get_stats for one side (1 host, 0 client): both run in one process in the loopback test. */
void cv_get_stats_side(int host, cv_stats* out);

/* Tests: drop this fraction (0..1) of the host's outgoing video datagrams, at random. */
void cv_test_set_send_loss(float fraction);
/* Tests: put the host's datagrams through an emulated bottleneck: `cap_kbps` (IP/UDP headers
 * counted), a drop-tail queue `queue_ms` deep, 1 ms of base delay. cap_kbps 0 = straight out. */
void cv_test_set_link(int cap_kbps, int queue_ms);
/* Datagrams the emulated bottleneck dropped (queue full). */
uint32_t cv_test_link_drops(void);

/* ---- the adaptive rate (host) ------------------------------------------------------------
 * The encoder's rate follows the path: down quickly on loss, on queueing delay (the client's
 * one-way delay over its minimum), on RTT growth, or when the client's reports stop; up slowly
 * (6% a second, after a 4-6 s hold) while the path is clean, never above the preset. A pure
 * state machine, fed one report at a time; the tests drive it directly. */
typedef struct cv_abr_fb {
    uint32_t expected, received;  /* datagrams in the interval, and those that came the first time */
    uint32_t bytes;               /* received in the interval (IP/UDP headers counted) */
    uint32_t interval_us;
    int      queue_ms;            /* -1 unknown */
    int      rtt_ms;              /* -1 unknown */
    int      missing;             /* 1: no report for CV_ABR_SILENT_MS */
} cv_abr_fb;

typedef struct cv_abr {
    int      max_kbps, min_kbps, kbps;
    uint64_t t_win, t_dec, t_inc, hold_until, t_rtt_min;
    uint32_t w_exp, w_got, w_bytes, w_us;
    int      w_queue, w_missing;
    int      rtt_ms, rtt_min_ms;
    int      episode_kbps;        /* the rate before this run of cuts (loss alone halves it at most) */
    uint64_t t_episode;
    /* the last window's reading, for the overlay and the tests */
    float    loss;
    int      queue_ms, recv_kbps;
    uint32_t decreases, increases;
    char     why[48];             /* the last change */
} cv_abr;

#define CV_ABR_SILENT_MS 1000
void cv_abr_init(cv_abr* a, int max_kbps, uint64_t now_us);
/* One report. Returns 1 when kbps changed. */
int  cv_abr_update(cv_abr* a, const cv_abr_fb* fb, uint64_t now_us);

/* ---- what the audio rides on (coop_audio.c) ------------------------------------------------
 * Host: one datagram (a CV_T_AUDIO packet, <= CV_DGRAM) to the friend on the video's socket;
 * -1 when no stream is up. Client: the handler for CV_T_AUDIO datagrams (receive thread; NULL
 * removes it), and the video's capture -> decoded delay as a modular host/client clock offset
 * (the same convention the audio uses: (uint32)local_us - capture_us), for lip sync. 0 until a
 * frame was decoded. */
int  cv_host_send_aux(const uint8_t* p, size_t n);
/* The pairing key (coop_auth.h, from the session): with one, every datagram the client sends
 * the host (NACK, KEYREQ, REPORT, HELLO) ends in a 16-byte HMAC, and the host acts on nothing
 * without it, nor on anything from another IP than the friend's; the client takes video and
 * audio only from the host's IP. NULL: none (the loopback tests). Before the starts. */
void cv_set_key(const uint8_t* key32);
typedef void (*cv_aux_fn)(const uint8_t* p, long n, uint64_t now_us);
void cv_client_set_aux(cv_aux_fn fn);
int  cv_client_video_transit(uint32_t* transit_us);

#ifdef __cplusplus
}
#endif
