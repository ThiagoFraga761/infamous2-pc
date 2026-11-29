/* PS3RECOMP_LOD_SCALE=k (0.25 .. 4.0): the draw-distance multiplier the
 * native scene walkers (jobbc11_native.c, job207_native.c) apply on top of
 * the game's own thresholds. Every LOD band radius and every "inside this
 * radius" test reaches k times farther, and the size-to-distance cull (a box
 * whose size^2 is below distance^2 * ratio is dropped) takes ratio / k^2, so
 * small props stay k times farther out. Below 1 the same arithmetic runs the
 * other way: LODs switch and small props drop out closer to the camera, which
 * is fewer draws for a GPU-bound machine (and for the RSX thread). Only the
 * native walk scales: a job
 * that falls back to the SPU keeps the game's distances, and the compare mode
 * (=2) forces 1 so the two outputs can still be compared.
 *
 * Unset, empty or 1: off, and both walkers are exactly what they were. */
#ifndef PORT_LOD_SCALE_H
#define PORT_LOD_SCALE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int on;
    uint32_t k;        /* float bits of k */
    uint32_t inv_k2;   /* float bits of 1 / k^2 */
} lod_scale_t;

static inline uint32_t lod_scale_bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

/* `compare`: the walker runs in compare mode, so the scale stays off. */
static inline const lod_scale_t* lod_scale_get(int compare, const char* who)
{
    static lod_scale_t s;
    static int init;
    if (!init) {
        const char* e = getenv("PS3RECOMP_LOD_SCALE");
        float k = e && *e ? strtof(e, NULL) : 1.0f;
        if (!(k >= 0.25f)) k = e && *e && k > 0.0f ? 0.25f : 1.0f;   /* also NaN, 0, negative */
        if (k > 4.0f) k = 4.0f;
        if (compare && k != 1.0f) {
            fprintf(stderr, "[%s] PS3RECOMP_LOD_SCALE=%s ignored in compare mode\n", who, e);
            k = 1.0f;
        }
        s.on = k != 1.0f;
        s.k = lod_scale_bits(k);
        s.inv_k2 = lod_scale_bits(1.0f / (k * k));
        if (s.on) fprintf(stderr, "[%s] draw distance x%.2f (PS3RECOMP_LOD_SCALE)\n", who, k);
        init = 1;
    }
    return &s;
}

/* A radius word scaled by k, unless it is one of the "always" radii near
 * FLT_MAX (exponent >= 2^62), which the walkers decide without the multiply
 * and which k would push into an overflow (and a fallback). */
static inline int lod_scale_radius_ok(uint32_t w) { return (w & 0x7F800000u) < (189u << 23); }

/* The size-to-distance ratio is divided by k^2, so k < 1 multiplies it by up to
 * 16: a ratio within 2^4 of overflowing (or already inf/NaN) is left alone. */
static inline int lod_scale_ratio_ok(uint32_t w) { return (w & 0x7F800000u) < (200u << 23); }

#endif
