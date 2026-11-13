/* The upscaler mod's camera arithmetic, shared by upscale_mod.c and the
 * offline test (tests/mv_test.c). Pure: no guest memory, no Vulkan. */
#ifndef UPSCALE_MATH_H
#define UPSCALE_MATH_H

#include <math.h>
#include <string.h>

/* ---- 4x4, column-major (m[c * 4 + r]), double ------------------------------ */
typedef struct { double m[16]; } m4;

static inline m4 m4_mul(const m4* a, const m4* b)
{
    m4 o;
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) {
            double s = 0.0;
            for (int k = 0; k < 4; k++) s += a->m[k * 4 + r] * b->m[c * 4 + k];
            o.m[c * 4 + r] = s;
        }
    return o;
}
/* 0 when singular. */
static inline int m4_inv(const m4* a, m4* out)
{
    const double* m = a->m;
    double inv[16];
    inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
    const double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (!(fabs(det) > 1e-30) || !isfinite(det)) return 0;
    for (int i = 0; i < 16; i++) out->m[i] = inv[i] / det;
    return 1;
}

/* The projection at +0xF0 as a column-vector matrix: which of row- or
 * column-vector layout it is in, from where the w = +-depth term sits. The
 * depth term generates w with a coefficient of magnitude 1; the other single
 * entry of a perspective (the z translation) is -n*f/(f-n) or alike, which
 * is not. 0 when it does not look like a perspective. */
static inline int ups_proj_column(const float pm[16], m4* out, int* depth_k)
{
    /* pm[i*4+j]: i the row in memory. Row-vector layout: clip_j = sum_i v_i * pm[i][j]. */
    int best_layout = -1, best_k = -1;
    double best = 1e9;
    for (int layout = 0; layout < 2; layout++) {
        for (int k = 0; k < 3; k++) {
            const double wk = layout == 0 ? pm[k * 4 + 3] : pm[3 * 4 + k];
            const double off = fabs(fabs(wk) - 1.0);
            if (off > 1e-2) continue;
            int others = 0;
            for (int i = 0; i < 4; i++) if (i != k) others += fabs(layout == 0 ? pm[i * 4 + 3] : pm[3 * 4 + i]) > 1e-5;
            /* The z translation -2nf/(f-n) comes out near 1 for a near plane
             * of 0.5: the coefficient nearer exactly 1 is the w term. */
            if (!others && off < best) { best = off; best_layout = layout; best_k = k; }
        }
    }
    if (best_layout < 0) return 0;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)   /* column form: clip_r = sum_c M[r][c] v_c */
            out->m[c * 4 + r] = best_layout == 0 ? pm[c * 4 + r] : pm[r * 4 + c];
    *depth_k = best_k + (best_layout << 4);
    return 1;
}


/* The CView's frame and projection as world -> guest clip (column form),
 * with clip z = z[0] * depth + z[1], w = z[2] * depth along the view axis
 * that is the depth. rows: +0x70..+0xAF (three axes, then the eye), pm:
 * +0xF0..+0x12F, both as the guest stores them. 0 when the projection is
 * not a perspective. */
static inline int ups_camera_from_cview(const float rows[16], const float pm[16], m4* world_to_clip,
                                        double z[3], int* layout)
{
    m4 P;
    int k = -1;
    for (int i = 0; i < 16; i++) if (!isfinite(rows[i]) || !isfinite(pm[i])) return 0;
    if (!ups_proj_column(pm, &P, &k)) return 0;
    /* world -> view frame: R (p - eye), R's rows the axes. */
    m4 V;
    memset(&V, 0, sizeof V);
    for (int r = 0; r < 3; r++) {
        double t = 0.0;
        for (int col = 0; col < 3; col++) {
            V.m[col * 4 + r] = rows[r * 4 + col];
            t += (double)rows[r * 4 + col] * rows[12 + col];
        }
        V.m[12 + r] = -t;
    }
    V.m[15] = 1.0;
    *world_to_clip = m4_mul(&P, &V);
    const int dk = k & 15;
    z[0] = P.m[dk * 4 + 2]; z[1] = P.m[3 * 4 + 2]; z[2] = P.m[dk * 4 + 3];
    if (layout) *layout = k;
    return 1;
}

/* guest NDC now (w = 1) -> guest clip of the previous frame, as floats. */
static inline int ups_reproj(const m4* now, const m4* prev, float out[16])
{
    m4 inv;
    if (!m4_inv(now, &inv)) return 0;
    const m4 re = m4_mul(prev, &inv);
    for (int i = 0; i < 16; i++) out[i] = (float)re.m[i];
    return 1;
}

/* View depth where the depth buffer holds d, for viewport z scale sz and
 * offset tz: |z_b / (ndc * z_s - z_a)|. */
static inline double ups_view_depth(const double z[3], double d, double sz, double tz)
{
    const double ndc = (d - tz) / (sz != 0.0 ? sz : 1.0);
    return fabs(z[1] / (ndc * z[2] - z[0]));
}

#endif
