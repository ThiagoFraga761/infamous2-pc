/* coop_follow.c - see coop_follow.h. C gnu11, pure functions. */
#include "coop_follow.h"

#include <math.h>
#include <string.h>

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

float coop_angle_wrap(float a)
{
    if (!isfinite(a)) return 0.0f;
    a = fmodf(a, 6.28318531f);
    if (a > 3.14159265f) a -= 6.28318531f;
    else if (a <= -3.14159265f) a += 6.28318531f;
    return a;
}

void coop_stick_from_i8(int8_t x, int8_t y, float* sx, float* sy)
{
    *sx = clampf((float)x / 127.0f, -1.0f, 1.0f);
    *sy = clampf(-(float)y / 127.0f, -1.0f, 1.0f);   /* raw y is down +, the game's is up + */
}

static uint8_t to_byte(float v)
{
    if (!isfinite(v)) return 128;
    long r = lroundf(v);
    return (uint8_t)(r < 0 ? 0 : r > 255 ? 255 : r);
}

void coop_stick_to_u8(float sx, float sy, uint8_t* lx, uint8_t* ly)
{
    *lx = to_byte(128.0f + sx * 127.0f);
    *ly = to_byte(128.0f - sy * 127.0f);
}

int8_t coop_u8_to_i8(uint8_t v)
{
    int d = (int)v - 128;
    return (int8_t)(d < -127 ? -127 : d > 127 ? 127 : d);
}

/* forward f = (cos yaw, sin yaw), right r = (sin yaw, -cos yaw): world = sy*f + sx*r,
 * which is atan2(-sx, sy) + yaw, the angle func_0018A824 gives */
void coop_stick_to_world(float sx, float sy, float yaw, float* wx, float* wy)
{
    const float c = cosf(yaw), s = sinf(yaw);
    *wx = sy * c + sx * s;
    *wy = sy * s - sx * c;
}

void coop_world_to_stick(float wx, float wy, float yaw, float* sx, float* sy)
{
    const float c = cosf(yaw), s = sinf(yaw);
    *sy = wx * c + wy * s;
    *sx = wx * s - wy * c;
}

void coop_stick_rotate(float sx, float sy, float yaw_from, float yaw_to, float* ox, float* oy)
{
    float wx, wy;
    coop_stick_to_world(sx, sy, yaw_from, &wx, &wy);
    coop_world_to_stick(wx, wy, yaw_to, ox, oy);
}

void coop_follow_init(coop_follow_t* f) { memset(f, 0, sizeof *f); }

static void unit_clamp(float* x, float* y)
{
    const float m = sqrtf(*x * *x + *y * *y);
    if (m > 1.0f) { *x /= m; *y /= m; }
}

void coop_follow_step(coop_follow_t* f, const coop_follow_in* in, coop_follow_out* out)
{
    const uint32_t now = in->now_ms | 1u;   /* 0 means "not running" in the timers */
    memset(out, 0, sizeof *out);
    if (!in->have || !isfinite(in->tx) || !isfinite(in->ty) || !isfinite(in->tz) ||
        !isfinite(in->cx) || !isfinite(in->cy) || !isfinite(in->cz)) {
        f->mid_since = f->z_since = 0;
        return;
    }
    const float ex = in->tx - in->cx, ey = in->ty - in->cy, ez = in->tz - in->cz;
    const float exy = sqrtf(ex * ex + ey * ey);
    out->exy = exy; out->ez = ez;

    /* stick: the remote's own, plus a pull toward where it is (Kp = 1, saturates at R) */
    float sx = isfinite(in->sx) ? in->sx : 0.0f, sy = isfinite(in->sy) ? in->sy : 0.0f;
    unit_clamp(&sx, &sy);
    const int idle = sx * sx + sy * sy < 0.05f * 0.05f;
    if (!(idle && exy < COOP_FOLLOW_DEAD)) {
        float cwx = ex / COOP_FOLLOW_R, cwy = ey / COOP_FOLLOW_R, csx, csy;
        unit_clamp(&cwx, &cwy);
        coop_world_to_stick(cwx, cwy, in->yaw, &csx, &csy);
        sx += csx; sy += csy;
        unit_clamp(&sx, &sy);
    }
    out->sx = sx; out->sy = sy;

    /* snap timers, with hysteresis bands so an error hovering on a limit does not flap */
    if (exy < COOP_FOLLOW_MID_CLEAR) f->mid_since = 0;
    else if (exy > COOP_FOLLOW_SNAP_MID && !f->mid_since) f->mid_since = now;
    if (!in->remote_grounded || fabsf(ez) < COOP_FOLLOW_Z_CLEAR) f->z_since = 0;
    else if (fabsf(ez) > COOP_FOLLOW_SNAP_Z && !f->z_since) f->z_since = now;

    if (f->snap_ms && now - f->snap_ms < COOP_FOLLOW_HOLDOFF_MS) return;
    int why = COOP_SNAP_NONE;
    if (exy > COOP_FOLLOW_SNAP_FAR) why = COOP_SNAP_FAR;
    else if (f->mid_since && now - f->mid_since >= COOP_FOLLOW_SNAP_MID_MS) why = COOP_SNAP_MID;
    else if (f->z_since && now - f->z_since >= COOP_FOLLOW_SNAP_Z_MS) why = COOP_SNAP_Z;
    if (!why) return;
    out->snap = why;
    f->snaps[why]++;
    f->snap_ms = now;
    f->mid_since = f->z_since = 0;
}

void coop_btn_init(coop_btn_t* b) { memset(b, 0, sizeof *b); }

uint16_t coop_btn_step(coop_btn_t* b, uint16_t pkt_btns, uint32_t age_ms, uint32_t now_ms)
{
    const uint16_t cur = age_ms <= COOP_BTN_STALE_MS ? pkt_btns : 0;
    const uint16_t rise = (uint16_t)(cur & ~b->last);
    uint16_t out = cur;
    for (int i = 0; i < 16; i++) {
        const uint16_t bit = (uint16_t)(1u << i);
        if (rise & bit) { b->hold_until[i] = now_ms + COOP_BTN_MIN_HOLD_MS; b->holding |= bit; }
        /* only a live deadline counts: a zeroed one would read as "later" on a clock past 2^31
         * ms (24.9 days of uptime); the window is short, so the difference never wraps */
        if (!(b->holding & bit)) continue;
        if ((int32_t)(b->hold_until[i] - now_ms) > 0) out |= bit;
        else b->holding &= (uint16_t)~bit;
    }
    b->last = cur;
    b->have = 1;
    return out;
}
