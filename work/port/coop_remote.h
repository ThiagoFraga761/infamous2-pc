/* Online co-op in the host's world ("remote play"): the friend's machine runs this same
 * executable in JOIN mode as a thin client. It does not boot the game: it shows the video of
 * P2's view that the host encodes and sends, plays the host's audio, and sends its controller
 * back, which the host feeds into pad port 1 (cellPad_remote_set). One world, the host's.
 *
 * Split of the work:
 *   coop_session.{c,h}   session: host/join/disconnect, handshake, keepalive, ping, input uplink,
 *                        the in-game overlay (Wi-Fi icon with ping, click -> panel).
 *   coop_video.{c,h}     video: host-side capture of P2's view + encode + packetize + send;
 *                        client-side receive + reassemble + decode + present.
 * This header is the contract between the two. Keep it C, no game headers.
 */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- session (coop_session.c) ---------------------------------------------------------- */
typedef enum { CR_OFF = 0, CR_HOSTING, CR_JOINING, CR_CONNECTED, CR_LOST } cr_state;

typedef struct {
    cr_state state;
    int      is_host;
    int      rtt_ms;            /* smoothed round trip, -1 unknown */
    float    loss_pct;          /* last 5 s */
    uint32_t video_kbps;        /* measured, either direction */
    uint32_t video_target_kbps; /* the host's adaptive encoder rate (0 unknown) */
    uint32_t video_max_kbps;    /* the preset's ceiling it climbs back to */
    int      audio_on;          /* host: sending the game's sound; friend: the host says it does */
    int      silent_ms;         /* time since the peer was last heard */
    char     peer[64];          /* "100.87.111.54:47100" */
} cr_status;

void cr_host(uint16_t port);                  /* listen; accept one friend */
void cr_join(const char* host_addr);          /* "ip[:port]" (IPv4, IPv6 in [..]) */
void cr_disconnect(void);
void cr_get_status(cr_status* out);

/* Added by the session (coop_session.c), for coop_video:
 *   ports: the session listens on CR_DEFAULT_PORT (or the player's); the friend's video receiver
 *   listens on the friend's session port + 1 unless set, and tells the host in HELLO. The session
 *   calls cv_host_start(peer_addr = the friend's numeric IP, no port, IPv6 without brackets,
 *   port = the friend's video port, width/height/fps/kbps of the quality preset) when a friend
 *   connects or the preset changes, cv_host_stop when the link is lost or ends, and
 *   cv_client_start_to(video port, "<host ip>:<host session port + 1>") / cv_client_stop around
 *   a JOIN: the host's video socket is expected on its session port + 1. All from the session's
 *   own thread; on the host it reads cv_get_stats() once a second for the overlay's kbps. */
#define CR_DEFAULT_PORT 47100
/* coop_video: the rate it measures (host: sent, friend: received); shown in the overlay and
 * passed to the other side. Any thread. */
void cr_report_video_kbps(uint32_t kbps);
/* coop_video (host): 1 when the player wants the port's overlay (Wi-Fi icon, panel) in the
 * friend's picture; 0 (default): capture P2's view before the UI pass. */
int  cr_overlay_in_video(void);

/* ---- video (coop_video.c), called by the session ---------------------------------------- */
/* Host: start/stop sending the P2 view to the peer's address on the session's socket pair. */
int  cv_host_start(const char* peer_addr, uint16_t port, int width, int height, int fps, int kbps);
void cv_host_stop(void);
/* Host renderer hook: one finished frame of P2's view (RGBA8 or the backend's native image,
 * see coop_video.c), with its presentation time. Cheap when no session is up. */
void cv_host_submit_rgba(const void* pixels, int width, int height, int stride, uint64_t pts_us);

/* Client: receive/decode; the window shows the latest decoded frame. */
int  cv_client_start(uint16_t port);
void cv_client_stop(void);
/* The latest decoded frame, or 0 if none new since the last call. */
int  cv_client_take_rgba(const void** pixels, int* width, int* height, int* stride);

/* ---- video, added by coop_video.c (additive; docs/coop/REMOTE_VIDEO.md) ------------------ */
/* Client: as cv_client_start, and also send a hello to the host's video port ("ip[:port]",
 * IPv6 in [..]; port defaults to `port`) every second until video arrives, so a NAT on the
 * friend's side opens the way back. host_addr NULL = cv_client_start. */
int  cv_client_start_to(uint16_t port, const char* host_addr);
/* Host: the local UDP port the video goes out from and NACKs/reports come back to (the
 * friend's hello goes to the host's session port + 1). Call before cv_host_start; default
 * CR_DEFAULT_PORT + 1; taken -> an ephemeral port (the client answers to the source anyway). */
void cv_host_set_local_port(uint16_t port);
/* Host: ask the encoder for an IDR on the next frame (the session may call it on (re)join). */
void cv_host_request_keyframe(void);
/* Host, for coop.c: 1 while the game should draw P2's view on alternate frames for the stream
 * although the local split screen is off (the backend keeps those frames off the window). */
int  cv_host_alternate(void);

typedef struct {
    int      running;           /* host or client side up */
    int      is_host;
    uint32_t kbps;              /* host: sent (incl. FEC/resends); client: received; last 1 s */
    float    loss_pct;          /* datagrams lost on the way, last 5 s (host: as the client reported) */
    float    fps;               /* frames encoded (host) / decoded (client), last 1 s */
    int      latency_ms;        /* client: capture -> decoded, valid only on one clock (loopback);
                                 * host: capture -> decoded on the friend's side + the report's way
                                 * back (~ RTT/2), from the client's reports; -1 unknown */
    float    encode_ms, decode_ms;   /* mean per frame, last 1 s */
    uint32_t frames, frames_lost, keyframes, nacks_sent, resent, fec_recovered, stale_dropped;
    /* host: the adaptive rate (coop_video.h cv_abr): what the encoder aims at now, the preset's
     * ceiling it climbs back to, how often it moved, keyframe requests held back by the pacing,
     * encoders reopened for a new rate (those without a live rate change); queue_ms: the one-way
     * delay over its minimum the client measured (host: as reported), -1 unknown */
    uint32_t target_kbps, max_kbps, rate_changes, idr_deferred, encoder_reopens;
    int      queue_ms;
    int      width, height;
    char     codec[32];         /* "h264_vaapi", "libx264", ... or "none (no FFmpeg)" */
} cv_stats;
void cv_get_stats(cv_stats* out);

/* Client presenter (SDL2): JOIN mode's main loop calls cv_present_frame() once per iteration on
 * the main thread. The first call opens the window ("inFAMOUS 2 - co-op"); each call shows the
 * latest decoded frame letterboxed (or the previous one again). Returns 1 when a new frame went
 * up, 0 when none, -1 when there is no window. Events stay the caller's: it keeps polling SDL
 * (SDL_QUIT, the controller) as it does. cv_present_window() is the SDL_Window*, NULL before. */
int   cv_present_frame(void);
/* Blocks until the decoder has a frame cv_present_frame has not shown yet, at most timeout_ms:
 * 1 when there is one. The main loop waits here instead of sleeping, so a frame goes up as soon
 * as it is decoded. */
int   cv_present_wait(int timeout_ms);
void  cv_present_close(void);
void* cv_present_window(void);
/* Drawn over the frame each cv_present_frame, before SDL_RenderPresent (the session's overlay):
 * `renderer` is the SDL_Renderer*, w/h the output size. NULL removes it. */
void  cv_present_set_overlay(void (*fn)(void* renderer, int w, int h, void* user), void* user);

#ifdef __cplusplus
}
#endif
