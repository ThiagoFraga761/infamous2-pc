/*
 * coop_net.h - UDP state link for the inFAMOUS 2 co-op prototype.
 * C (gnu11), IPv4 only, pthreads (winpthreads on MinGW).
 *
 * Publishing faster than the 60 Hz send rate keeps a button pressed in a
 * frame that was never sent: the pending packet carries the OR of the
 * buttons published since the last send, so a one-frame tap is not lost.
 *
 * Two layers:
 *   - singleton API (coop_net_start/stop/publish/remote/stats) for coop.c;
 *   - handle API (coop_net_open/close/..._h) that the singleton wraps, so
 *     several endpoints can live in one process (tests, tools).
 *
 * All times are milliseconds from coop_net_now_ms() (monotonic, wraps at 2^32).
 * Pass the same timebase to coop_net_remote().
 */
#ifndef COOP_NET_H
#define COOP_NET_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COOP_NET_MAGIC        0x54454E43u /* bytes "CNET" on the wire */
#define COOP_NET_VERSION      2u   /* 2 = v1 + right stick, camera yaw, input counter (NET_V2 M1) */
#define COOP_NET_PKT_SIZE     72u

#define COOP_NET_INTERP_DELAY_MS 100u  /* render this far behind the newest data */
#define COOP_NET_EXTRAP_MAX_MS   250u  /* extrapolate with velocity up to here, then freeze */
#define COOP_NET_SILENCE_MS      2000u /* remote() returns 0 after this much silence */
#define COOP_NET_MAX_SEND_HZ     60u
#define COOP_NET_KEEPALIVE_MS    1000u

/* coop_state.flags */
#define COOP_FLAG_AIRBORNE 0x01u
#define COOP_FLAG_DEAD     0x02u
#define COOP_FLAG_CUTSCENE 0x04u

typedef struct coop_state {
    float    x, y, z;          /* world position */
    float    vx, vy, vz;       /* velocity, world units per second */
    float    heading;          /* radians */
    int8_t   stick_x, stick_y;
    uint16_t buttons;          /* button mask */
    uint16_t anim_clip;        /* 0 = unknown */
    uint16_t anim_time_ms;     /* 0 = unknown */
    uint8_t  flags;            /* COOP_FLAG_* */
    uint32_t hero_id;          /* hero record id */
    /* version 2: the sender's raw pad and camera (docs/coop/NET_V2.md section 8) */
    int8_t   rstick_x, rstick_y; /* right stick, raw - 128 (x right, y down) */
    float    cam_yaw;          /* radians: atan2(view+0x74, view+0x70) of the sender's view */
    uint16_t input_seq;        /* +1 per published frame; tells a new input sample from a resend */
} coop_state;

typedef struct coop_net_stat_s {
    uint64_t sent;             /* datagrams handed to the socket */
    uint64_t received;         /* valid, in-order datagrams accepted */
    uint64_t rejected;         /* bad size/magic/version/checksum/NaN */
    uint64_t lost;             /* sequence gaps never filled */
    uint64_t out_of_order;     /* old or duplicate sequence, dropped */
    int32_t  rtt_ms;           /* smoothed round trip, -1 until the peer echoes */
    uint32_t last_rx_age_ms;   /* ms since last accepted datagram, UINT32_MAX if none */
} coop_net_stat_t;

/* ---- wire format (little-endian, 72 bytes, version 2) -----------------------
 *  0 u32 magic   4 u8 version   5 u8 kind   6 u16 echo_delay_ms
 *  8 u32 seq    12 u32 ts_ms   16 u32 echo_ts_ms
 * 20 f32 x,y,z  32 f32 vx,vy,vz  44 f32 heading
 * 48 i8 stick_x  49 i8 stick_y  50 u16 buttons
 * 52 u16 anim_clip  54 u16 anim_time_ms  56 u8 flags  57 u8 reserved(0)
 * 58 u32 hero_id
 * 62 i8 rstick_x  63 i8 rstick_y  64 u16 cam_yaw (2*pi/65536)  66 u16 input_seq
 * 68 u16 reserved(0)  70 u16 fletcher16 over bytes 0..69
 * (the 96-byte packet of NET_V2.md section 4 will be version 3)
 */
#define COOP_NET_K_ECHO    0x01u   /* echo_ts_ms/echo_delay_ms valid */
#define COOP_NET_K_NOSTATE 0x02u   /* keepalive without state */

typedef struct coop_net_hdr {
    uint8_t  kind;
    uint16_t echo_delay_ms;
    uint32_t seq, ts_ms, echo_ts_ms;
} coop_net_hdr;

enum {
    COOP_NET_E_SIZE = -1, COOP_NET_E_MAGIC = -2, COOP_NET_E_VERSION = -3,
    COOP_NET_E_CSUM = -4, COOP_NET_E_NAN = -5
};

/* s may be NULL when kind has COOP_NET_K_NOSTATE. Returns 0, or E_NAN. */
int coop_net_pkt_encode(uint8_t out[COOP_NET_PKT_SIZE], const coop_net_hdr* h, const coop_state* s);
/* Returns 0 or a negative COOP_NET_E_*. s is zeroed for NOSTATE packets. */
int coop_net_pkt_decode(const uint8_t* in, size_t len, coop_net_hdr* h, coop_state* s);

uint32_t coop_net_now_ms(void);

/* ---- singleton API ---------------------------------------------------------
 * send_ip_port: "a.b.c.d:port" or NULL (receive only). recv_port 0 = none.
 * Returns 0 on success, -1 on error (already started, bad address, socket). */
int  coop_net_start(const char* send_ip_port, int recv_port);
void coop_net_stop(void);
void coop_net_publish(const coop_state* s);                 /* game thread, each frame */
int  coop_net_remote(coop_state* out, uint32_t now_ms);     /* 1 = state available */
/* The newest accepted packet as it came, no interpolation delay (input path, NET_V2 R8).
 * Its buttons also carry every button seen in a packet accepted since the previous call,
 * so a tap that arrived and was released between two reads is still seen once.
 * age_ms: ms since it arrived; rx_count: accepted packets so far (changes = a new one).
 * Returns 1 when there is one and the link is not silent (COOP_NET_SILENCE_MS). */
int  coop_net_latest(coop_state* out, uint32_t now_ms, uint32_t* age_ms, uint64_t* rx_count);
void coop_net_stats(coop_net_stat_t* out);

/* ---- handle API ----------------------------------------------------------- */
typedef struct coop_net coop_net_t;
coop_net_t* coop_net_open(const char* send_ip_port, int recv_port);
void        coop_net_close(coop_net_t* n);
void        coop_net_publish_h(coop_net_t* n, const coop_state* s);
int         coop_net_remote_h(coop_net_t* n, coop_state* out, uint32_t now_ms);
int         coop_net_latest_h(coop_net_t* n, coop_state* out, uint32_t now_ms, uint32_t* age_ms, uint64_t* rx_count);
void        coop_net_stats_h(coop_net_t* n, coop_net_stat_t* out);

#ifdef COOP_NET_TEST
/* Offline endpoint: no socket, no threads; feed it with coop_net_test_inject. */
coop_net_t* coop_net_test_open_offline(void);
typedef int (*coop_net_drop_fn)(void* user, uint32_t seq);   /* nonzero = drop on send */
void coop_net_test_set_drop(coop_net_t* n, coop_net_drop_fn fn, void* user);
/* Feed a raw datagram into the receive path with an explicit arrival time. */
void coop_net_test_inject(coop_net_t* n, const uint8_t* pkt, size_t len, uint32_t arrival_ms);
/* The state the next send would carry; 0 when nothing is pending. */
int coop_net_test_pending(coop_net_t* n, coop_state* out);
#endif

#ifdef __cplusplus
}
#endif
#endif /* COOP_NET_H */
