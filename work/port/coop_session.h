/* coop_session.h - the session half of online co-op in the host's world (coop_remote.h).
 * C (gnu11/gnu17), UDP over IPv6 and IPv4, pthreads (winpthreads on MinGW). No game headers:
 * the host's pad port is reached through a sink the port installs (ui.cpp, cellPad_remote_set),
 * so the tests run it on localhost without the game. docs/coop/REMOTE_SESSION.md.
 *
 * One host, one friend. The host listens on a UDP port (default 47100, dual stack); the friend
 * (JOIN mode, a thin client that never boots the game) sends HELLO with its build id and the
 * port its video receiver listens on; the host answers WELCOME or REJECT. Connected:
 *   friend -> host  INPUT at 120 Hz: the newest pad sample and the three before it, so a lost
 *                   datagram costs nothing and a tap shorter than a packet still arrives;
 *   host -> friend  STATE at 20 Hz: the host's video rate (measured, adaptive target, ceiling),
 *                   quality, split screen, audio on.
 * Every datagram echoes the newest peer timestamp (RTT, smoothed 1/8) and carries the loss its
 * sender measured on what it received (last 5 s). 3 s of silence is a lost link: the friend
 * sends HELLO again every second until the host answers (reconnect), and every CS_REBIND_MS
 * opens a new socket and resolves the name again (the network under it may have changed); the
 * host keeps the slot, sets P2's pad to rest, and takes the friend back, by address, or a new
 * one. No INPUT for CS_INPUT_STALE_MS also rests P2's pad. DISCONNECT ends it on purpose.
 *
 * Pairing (coop_auth.h): every datagram but REJECT ends in a 16-byte HMAC-SHA256 under the key
 * made from the host's code, and is dropped without it; a seq replay window drops copies. A
 * HELLO from an address the host has not seen answer is not believed until it echoes the
 * CHALLENGE's cookie (an HMAC of that address and the time): only then does the friend's
 * address (and the video port in that HELLO) become where the video goes. Replies to strangers
 * and their log lines are rate-limited per address.
 *
 * Wire (little-endian). The 28-byte header and the REJECT payload never change between
 * protocol versions, so a mismatched build can always be told why it was refused:
 *    0 u32 magic "CSES"   4 u8 proto   5 u8 type   6 u8 flags (1 = echo valid)
 *    7 u8 rx_loss (percent the sender lost of what it was sent, 255 = unknown)
 *    8 u32 session        12 u32 seq   16 u32 ts_ms   20 u32 echo_ts_ms
 *   24 u16 echo_delay_ms  26 u16 payload length
 *   28 payload ...        then 16 bytes HMAC-SHA256 over everything before it (REJECT, and any
 *                         other protocol's datagram: u32 FNV-1a instead)
 *   HELLO +0 nonce +4 u16 video port +6 quality +8 build[48] +56 name[32] +88 u64 cookie (0: none)
 *   CHALLENGE +0 the HELLO's nonce +8 u64 cookie
 */
#ifndef COOP_SESSION_H
#define COOP_SESSION_H

#include <stddef.h>
#include <stdint.h>
#include "coop_remote.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CS_PROTO_NUM        2               /* 2: analog L2/R2 in INPUT, rate and audio in STATE */
/* Bumped with any other change on the wire (the video's, the audio's, a payload's layout).
 * "p<proto>.<rev>" is what two builds must share: the friend's infamous_join from another
 * commit plays with the host as long as it is equal. */
#define CS_NET_REV          1
#define CS_PROTO            ((unsigned)CS_PROTO_NUM)
#define CS_MAGIC            0x53455343u     /* bytes "CSES" */
#define CS_HDR              28u
#define CS_MAX_PKT          192u
#define CS_HELLO_LEN        96u             /* HELLO payload (88 before the cookie: what a REJECT needs) */
#define CS_CHAL_LEN         16u
#define CS_INPUT_HZ         120u
#define CS_STATE_HZ         20u
#define CS_HISTORY          4               /* samples per INPUT packet */
#define CS_LOST_MS          3000u           /* silence before a link counts as lost */
#define CS_HELLO_RETRY_MS   500u            /* while joining */
#define CS_RECONNECT_MS     1000u           /* while lost */
#define CS_JOIN_GIVEUP_MS   20000u          /* first join with no answer: give up */
#define CS_REBIND_MS        8000u           /* lost this long: new socket, the name resolved again */
#define CS_INPUT_STALE_MS   250u            /* host: no INPUT this long -> P2's pad goes neutral */
#define CS_BUILD_MAX        48

enum { CS_T_HELLO = 1, CS_T_WELCOME, CS_T_REJECT, CS_T_INPUT, CS_T_STATE, CS_T_DISCONNECT, CS_T_CHALLENGE };
enum { CS_REJ_PROTO = 1, CS_REJ_BUILD = 2, CS_REJ_BUSY = 3, CS_REJ_CODE = 4 };
enum { CS_BYE_USER = 1, CS_BYE_SHUTDOWN = 2 };

/* One pad report, CELL_PAD_CTRL_* buttons, sticks 0..255 (128 = centre), analog L2/R2 0..255
 * (0 = released; the L2/R2 bits in buttons are the digital press). 8 bytes on the wire. */
typedef struct cs_sample { uint16_t buttons; uint8_t lx, ly, rx, ry, l2, r2; } cs_sample;
#define CS_SAMPLE_BYTES 8
/* A pad at rest: nothing held, sticks centred, triggers released. */
static inline cs_sample cs_neutral(void) { cs_sample p = { 0, 128, 128, 128, 128, 0, 0 }; return p; }

/* Video quality presets (the host's choice, capped by the friend's). */
typedef struct cs_quality { const char* name; int width, height, fps, kbps; } cs_quality;
#define CS_QUALITY_N 3
const cs_quality* cs_quality_preset(int q);      /* clamped to 0..CS_QUALITY_N-1 */

/* The build id: "if2-<PORT_BUILD_ID>-p<proto>.<rev>". The two sides compare the part from the
 * last '-' (protocol and wire revision); the commit is for the log and the refusal message. */
const char* cs_build_id(void);

/* "1.2.3.4", "1.2.3.4:5", "[fd7a::1]:5", "fd7a::1" (bare IPv6: default port), "name:5".
 * host gets the host part without brackets. 0, or -1 on a malformed one. */
int cs_parse_addr(const char* in, char* host, size_t hostn, uint16_t* port, uint16_t def_port);

/* ---- handle API (several endpoints per process: the tests) ---------------------------- */
typedef struct cs cs_t;
typedef struct cs_opts {
    const char* build;        /* NULL: cs_build_id() */
    uint16_t video_port;      /* join: where this side's video receiver listens; 0 = port+1 */
    int quality;              /* host: preset; join: the most this friend wants */
    int split;                /* host: split screen on, reported to the friend */
    int manual_input;         /* join: samples only from cs_send_sample (tests) */
    unsigned lost_ms;         /* 0 = CS_LOST_MS */
    unsigned rebind_ms;       /* join: 0 = CS_REBIND_MS */
    int no_video;             /* never call coop_video (tests) */
    int any_build;            /* host: accept another build (PS3RECOMP_COOP_ANY_BUILD=1) */
    const char* code;         /* the pairing code ("K7QX-M2PD"); NULL/"" = no secret (tests) */
} cs_opts;

/* Host: bind the port (IPv6 dual stack, else IPv4). NULL on failure, with why in err. */
cs_t* cs_open_host(uint16_t port, const cs_opts* o, char* err, size_t errn);
/* Join: resolves and connects in its own thread; failures show in the status and cs_error. */
cs_t* cs_open_join(const char* addr, uint16_t def_port, const cs_opts* o);
/* Send DISCONNECT, stop video, join the thread, free. */
void  cs_close(cs_t* s);

void  cs_status(cs_t* s, cr_status* out);
/* The last reason the session ended or was refused, in the player's language; "" if none. */
void  cs_error(cs_t* s, char* out, size_t n);

/* Join: the local pad, as often as it is read. The 120 Hz sender takes the newest sticks and
 * every button pressed since its previous sample. */
void  cs_pad(cs_t* s, const cs_sample* p);
/* Join, manual_input: one sample now, in a packet of its own (with the 3 before it). */
int   cs_send_sample(cs_t* s, const cs_sample* p);

/* Host: where the friend's pad goes. active = 0: the friend left, give the port back. */
typedef void (*cs_pad_sink)(void* user, int active, const cs_sample* p);
void  cs_set_pad_sink(cs_t* s, cs_pad_sink fn, void* user);
/* Host: each new sample, in order, once (tests). */
typedef void (*cs_sample_fn)(void* user, uint32_t seq, const cs_sample* p);
void  cs_set_sample_cb(cs_t* s, cs_sample_fn fn, void* user);
/* Either side: drop outgoing datagrams (tests). Nonzero = drop. */
typedef int (*cs_drop_fn)(void* user, int type, uint32_t seq);
void  cs_set_drop(cs_t* s, cs_drop_fn fn, void* user);
/* Tests: added to this process's millisecond clock (the 32-bit wrap at 49.7 days, the sign flip
 * at 24.9). Set before opening a session. */
void  cs_test_clock_offset_ms(uint32_t ms);
/* Tests: the last HELLO this endpoint sent, sealed (a capture to replay). Its size, 0 if none. */
size_t cs_test_last_hello(cs_t* s, uint8_t* out, size_t cap);

void  cs_set_quality(cs_t* s, int q);            /* host: restarts the video; join: asks */
void  cs_set_split(cs_t* s, int on);             /* host: reported to the friend */
void  cs_report_video_kbps(cs_t* s, uint32_t kbps);
/* Host: the video's adaptive rate (target, the preset's ceiling) and whether audio goes out,
 * for STATE (the friend's overlay shows them). */
void  cs_report_video_rate(cs_t* s, uint32_t target_kbps, uint32_t max_kbps, int audio_on);

typedef struct cs_counters {
    uint64_t tx, rx, rejected;           /* datagrams sent / accepted / refused (bad or foreign) */
    uint64_t samples, samples_lost;      /* host: input samples applied / never seen */
    uint32_t refused_peers;              /* host: HELLOs answered with REJECT */
    uint32_t neutral_feeds;              /* host: times P2's pad was set to rest (stale input, link lost) */
    uint32_t rebinds;                    /* join: sockets rebuilt while the host was lost */
    uint64_t bad_mac, replayed;          /* datagrams with a wrong code / seen before */
    uint32_t challenges, rate_limited;   /* host: cookies sent; replies or log lines held back */
    int      quality;                    /* the preset in use */
    int      peer_split;                 /* join: the host's split screen */
} cs_counters;
void  cs_get_counters(cs_t* s, cs_counters* out);

/* ---- the process's session (coop_remote.h's cr_*), and what the UI needs besides ----- */
void  cr_set_pad_sink(cs_pad_sink fn, void* user);   /* before cr_host */
/* overlay_in_video: settings' [coop] overlay_in_video, returned by cr_overlay_in_video. coop_video
 * captures P2's view before the UI pass, so today the overlay never reaches the friend. */
void  cr_set_opts(int quality, int split, int overlay_in_video, uint16_t video_port);
/* The pairing code: the host's own (shown in its panel), or the one the friend typed. Before
 * cr_host / cr_join. cr_join also takes "addr#CODE". */
void  cr_set_code(const char* code);
void  cr_set_quality(int q);
void  cr_client_pad(const cs_sample* p);
void  cr_last_error(char* out, size_t n);
/* Why the last session ended by itself, for a JOIN window that tries again on its own (a host
 * that left or never answered) but not after a refusal. */
enum { CR_END_NONE = 0, CR_END_USER, CR_END_REFUSED, CR_END_CODE, CR_END_HOST_LEFT, CR_END_NO_ANSWER, CR_END_BAD_ADDR };
int   cr_last_end(void);
int   cr_quality(void);
int   cr_peer_split(void);

/* This machine's addresses worth giving a friend: Tailscale first, then LAN, then public
 * IPv6, as "label|address" lines. Returns the count (at most cap). */
int   cs_local_addrs(char out[][96], int cap);

#ifdef __cplusplus
}
#endif
#endif /* COOP_SESSION_H */
