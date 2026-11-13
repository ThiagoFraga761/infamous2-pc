/* coop_audio.h - the game's sound for the friend in online co-op (docs/coop/REMOTE_AUDIO.md).
 *
 * Host:   cellAudio's final mix (the toolkit's audio_tap.h: stereo float, 48 kHz, 256-frame blocks)
 *         -> a ring -> an encoder thread: Opus, 10 ms frames, CELT low delay -> one CV_T_AUDIO
 *         datagram per frame carrying that frame and the previous one again (a lost datagram is
 *         covered by the next) -> the video's UDP socket (cv_host_send_aux): no extra port, the
 *         NAT the video opened, the video's address following.
 * Client: the video's receive thread hands CV_T_AUDIO datagrams to ca_client_on_packet ->
 *         decode in order (the redundant copy, else Opus concealment, for a hole) -> a PCM ring
 *         -> the SDL audio device's callback (ca_client_pull) plays it through a jitter buffer
 *         whose depth follows the arrival jitter and the video's delay, so sound and picture stay
 *         within CA_SYNC_MS of each other: playback runs up to 2% fast or slow to reach the
 *         depth (no clicks), a big excess is dropped at once, an empty ring re-buffers.
 *
 * Wire (little-endian, inside the video's datagram format, coop_video.h):
 *   +0 u16 'CV'  +2 u8 CV_T_AUDIO  +3 u8 flags (1 = a redundant copy follows)
 *   +4 u32 seq (one per frame)  +8 u32 capture time of its first sample (host us, wraps)
 *   +12 u16 samples per channel  +14 u16 primary bytes  +16 u16 redundant bytes  +18 u16 0
 *   +20 the frame's Opus packet, then the previous frame's
 *
 * Without libopus at build time (COOP_HAVE_OPUS unset) everything links, logs why, and the
 * friend's video plays silent. CA_NO_DEVICE: no SDL (the tests pull the samples themselves). */
#ifndef COOP_AUDIO_H
#define COOP_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CA_RATE      48000
#define CA_FRAME     480          /* 10 ms */
#define CA_HDR       20
#define CA_SYNC_MS   60           /* sound vs picture, at most */

/* ---- host -------------------------------------------------------------------------------- */
/* Start the encoder and take the mix (the session, when the video starts). Idempotent. */
void ca_host_start(void);
void ca_host_stop(void);
/* Stereo float frames from the mix (the tap calls this; the tests too). now_us: cv_now_us()
 * when they were mixed. Cheap; never blocks on the encoder. */
void ca_host_submit(const float* stereo, unsigned frames, uint64_t now_us);

/* ---- client ------------------------------------------------------------------------------ */
/* The decoder, the video's hand-off and the SDL device (the session, after the video). */
int  ca_client_start(void);
/* open_device 0: no SDL device, ca_client_pull is called by the caller (tests). */
int  ca_client_start_ex(int open_device);
void ca_client_stop(void);
/* One CV_T_AUDIO datagram, as it arrived (the video's receive thread). */
void ca_client_on_packet(const uint8_t* p, long n, uint64_t now_us);
/* `frames` stereo frames for the device into out (interleaved). Returns frames of real sound
 * (the rest is silence: buffering, or nothing yet). */
int  ca_client_pull(float* out, int frames, uint64_t now_us);
/* 0..1 (persisted by the UI as [coop] volume), and mute. Any thread. */
void  ca_client_set_volume(float v);
void  ca_client_set_mute(int on);
float ca_client_volume(void);
int   ca_client_muted(void);
/* The picture's capture -> on-screen delay, as cv_client_video_transit gives it; NULL: no
 * picture to follow (the jitter alone sets the depth). */
void ca_set_video_clock(int (*fn)(uint32_t* transit_us));

typedef struct ca_stats {
    int      running, is_host, have_opus;
    uint32_t kbps;                /* host: sent (incl. redundancy); client: received; last 1 s */
    uint32_t packets;             /* host: sent; client: received */
    uint32_t lost, recovered, concealed, late, underruns;
    uint32_t dropped_ms;          /* client: sound thrown away to catch up */
    int      buffer_ms, target_ms, jitter_ms, device_ms;
    int      drift_ms;            /* client: sound later (+) or earlier (-) than the picture;
                                   * INT32_MIN without a picture to compare */
    float    volume;
    int      muted;
} ca_stats;
void ca_get_stats(ca_stats* out);           /* the side that runs (host first) */
void ca_get_stats_side(int host, ca_stats* out);

/* ---- tests ------------------------------------------------------------------------------- */
/* Host: packets go to fn instead of the video's socket; sync = 1 encodes inside ca_host_submit
 * (no thread, the caller's clock). */
void ca_test_host_sink(void (*fn)(const uint8_t* p, size_t n, uint64_t now_us), int sync);
/* Client: the device's own delay (default: what SDL reports, 10 ms without a device). */
void ca_test_set_device_ms(int ms);

#ifdef __cplusplus
}
#endif
#endif
