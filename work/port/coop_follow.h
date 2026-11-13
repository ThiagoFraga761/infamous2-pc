/*
 * coop_follow.h - pure pieces of the network co-op avatar (docs/coop/NET_V2.md
 * sections 2.4-2.6, milestone M1). No guest memory, no clock, no I/O: the game
 * side (coop_netplay.c) feeds them numbers and the tests (tests/coop_net_test.c)
 * run them without the game.
 *
 * Angles. The game measures the stick against a view with func_0018A824:
 *     world angle = atan2(-sx, sy) + atan2(view[+0x74], view[+0x70])
 * (sx right +, sy up +, as the pad floats at pad+4/+8), and a hero's heading is
 * atan2(obj[+0xB4], obj[+0xB0]) through the same func_005DA930. So "yaw" here is
 * atan2(fy, fx) of a camera's forward vector, and a world direction (wx, wy) has
 * the angle atan2(wy, wx).
 *
 * Raw sticks are the cellPad bytes: 0..255, centre 128, x right +, y DOWN +.
 * On the wire they travel as raw - 128 in an int8.
 */
#ifndef COOP_FOLLOW_H
#define COOP_FOLLOW_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- stick <-> world ------------------------------------------------------ */
/* game stick floats (x right +, y up +) from a wire int8 pair, and back to raw bytes */
void    coop_stick_from_i8(int8_t x, int8_t y, float* sx, float* sy);
void    coop_stick_to_u8(float sx, float sy, uint8_t* lx, uint8_t* ly);   /* clamps per axis */
int8_t  coop_u8_to_i8(uint8_t v);                                         /* raw - 128, clamped to +-127 */
/* world direction of a stick seen through a camera of that yaw, and the inverse */
void    coop_stick_to_world(float sx, float sy, float yaw, float* wx, float* wy);
void    coop_world_to_stick(float wx, float wy, float yaw, float* sx, float* sy);
/* a stick held against camera yaw_from, re-expressed for camera yaw_to (same world direction) */
void    coop_stick_rotate(float sx, float sy, float yaw_from, float yaw_to, float* ox, float* oy);
float   coop_angle_wrap(float a);                                         /* into (-pi, pi] */

/* ---- position follow and snap (NET_V2 2.4) -------------------------------- */
#define COOP_FOLLOW_R          300.0f   /* error that saturates the correction stick (cm) */
#define COOP_FOLLOW_DEAD       40.0f    /* no correction below this when the remote stands still */
#define COOP_FOLLOW_SNAP_FAR   800.0f   /* xy error: snap at once */
#define COOP_FOLLOW_SNAP_MID   250.0f   /* xy error held this long ... */
#define COOP_FOLLOW_SNAP_MID_MS 1500u   /* ... snaps */
#define COOP_FOLLOW_MID_CLEAR  200.0f   /* xy error under this resets the mid timer (hysteresis) */
#define COOP_FOLLOW_SNAP_Z     300.0f   /* z error while the remote stands on ground ... */
#define COOP_FOLLOW_SNAP_Z_MS  1000u    /* ... this long snaps */
#define COOP_FOLLOW_Z_CLEAR    250.0f   /* z error under this resets the z timer */
#define COOP_FOLLOW_HOLDOFF_MS 500u     /* no second snap this soon after one */

enum { COOP_SNAP_NONE = 0, COOP_SNAP_FAR, COOP_SNAP_MID, COOP_SNAP_Z };

typedef struct coop_follow {
    int      started;
    uint32_t mid_since, z_since, snap_ms;   /* 0 = not running */
    uint32_t snaps[4];                      /* per reason */
} coop_follow_t;

typedef struct coop_follow_in {
    uint32_t now_ms;
    int      have;                 /* fresh remote data */
    float    tx, ty, tz;           /* where the remote is now (newest state + v * age) */
    int      remote_grounded;
    float    cx, cy, cz;           /* the clone */
    float    sx, sy;               /* remote stick, already in the local camera's frame */
    float    yaw;                  /* local camera yaw the clone's stick is measured against */
} coop_follow_in;

typedef struct coop_follow_out {
    float sx, sy;                  /* stick to feed the clone (|s| <= 1) */
    int   snap;                    /* COOP_SNAP_*: put the clone on (tx,ty,tz) now */
    float exy, ez;                 /* error used */
} coop_follow_out;

void coop_follow_init(coop_follow_t* f);
void coop_follow_step(coop_follow_t* f, const coop_follow_in* in, coop_follow_out* out);

/* ---- buttons (NET_V2 2.6) ------------------------------------------------- */
#define COOP_BTN_MIN_HOLD_MS 50u   /* a press stays down at least this long (>= 2 frames at 60 Hz) */
#define COOP_BTN_STALE_MS    150u  /* no packet this long: everything is released */

typedef struct coop_btn {
    uint16_t last;                 /* buttons of the newest sample */
    uint32_t hold_until[16];
    uint16_t holding;         /* the buttons whose hold_until is live */
    int      have;
} coop_btn_t;

void     coop_btn_init(coop_btn_t* b);
/* pkt_btns: buttons of the newest packet; age_ms: how old it is; returns what to feed now */
uint16_t coop_btn_step(coop_btn_t* b, uint16_t pkt_btns, uint32_t age_ms, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
#endif /* COOP_FOLLOW_H */
