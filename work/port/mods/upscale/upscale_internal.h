/* The upscaler mod's pieces talking to each other (not for the base port). */
#ifndef UPSCALE_INTERNAL_H
#define UPSCALE_INTERNAL_H

#include <stdint.h>
#include "rsx_upscale_hooks.h"

#ifdef __cplusplus
extern "C" {
#endif

/* UPS_FSR2.. are UPSCALE_M_FSR2.. + 1 (upscale_mod.h). */
enum { UPS_NONE = 0, UPS_FSR2, UPS_FSR3, UPS_FSR4, UPS_DLSS, UPS_XESS, UPS_N_METHODS };
#define UPS_MAX_OBJ 16
enum { UPS_DBG_OFF = 0, UPS_DBG_MV, UPS_DBG_ERROR, UPS_DBG_DEPTH, UPS_DBG_HUD, UPS_DBG_N };

/* Read once by upscale_mod_init, from the environment. */
typedef struct ups_config {
    int   method;          /* PS3RECOMP_TU: none, fsr2, dlss, xess */
    int   debug;           /* PS3RECOMP_VK_MV_DEBUG: 0 off, 1 vectors, 2 reprojection error, 3 depth */
    int   jitter;          /* PS3RECOMP_TU_JITTER: 0 none (A/B) */
    float jitter_sign;     /* PS3RECOMP_TU_JITTER_SIGN: -1 flips the y of the jitter handed over */
    int   cam_lag;         /* PS3RECOMP_TU_CAM_LAG: the snapshot of flip n - lag is frame n's */
    float sharpness;       /* PS3RECOMP_TU_SHARPNESS 0..1 */
    float ratio;           /* PS3RECOMP_TU_QUALITY as output / render */
    int   log;             /* PS3RECOMP_TU_LOG */
} ups_config;
extern ups_config g_ups_cfg;

/* One presented frame, from the drain to the Vulkan side (upscale_vk.c). */
typedef struct ups_frame {
    uint32_t seq;          /* frames presented */
    int      scene;        /* a 3D frame: depth, viewport and camera below are good */
    uint32_t zeta;         /* engine depth handle of the scene */
    uint32_t zgw, zgh;     /* the scene's clip size, guest pixels */
    float    xf[8];        /* the scene draws' viewport transform, without the jitter */
    float    jx, jy;       /* the jitter its draws got, render pixels (y down) */
    int      has_cam;      /* reproj, z_* are good */
    float    reproj[16];   /* guest NDC now -> guest clip of the previous frame, column-major */
    /* Objects that moved on their own (a car, a running NPC's body): where
     * they are now on screen -- guest NDC rect and depth range -- and their
     * own reprojection, which wins over the camera's inside it. */
    uint32_t n_obj;
    struct { float rect[4], z[2], m[16]; } obj[UPS_MAX_OBJ];
    float    z_a, z_b, z_s;/* view depth from guest NDC z: |z_b / (ndc * z_s - z_a)| */
    float    near_z, far_z, fov_y;
    int      reset;        /* history is no good: a cut, the first frame, a resize */
    int      split;        /* split screen: two views take turns, nothing temporal */
    int      repeat;       /* nothing was drawn since the last present: it shows that frame again */
    uint32_t hud_snap;     /* engine texture: the display buffer just before its HUD, 0 none */
    uint32_t zkept;        /* engine texture (R32F): the scene's depth just before the game cleared it, 0 none */
} ups_frame;

/* Drain side -> Vulkan side, one per engine present, in order. */
void ups_frame_push(const ups_frame* f);
int  ups_frame_pop(ups_frame* f);

/* Vulkan side -> drain side: the size the frame is drawn at, for the jitter's NDC, and the size
 * the upscaler makes of it, for the jitter's phase count (0, 0: not upscaled, no jitter). */
void ups_set_render_size(uint32_t w, uint32_t h, uint32_t dw, uint32_t dh);

/* upscale_vk.c */
void ups_vk_frame(void);
int  ups_vk_scale(const rsx_ups_vk_ctx* c, rsx_ups_vk_out* out);
void ups_vk_shutdown(void* device);
void ups_vk_instance_setup(rsx_ups_vk_inst* s);
void ups_vk_device_setup(rsx_ups_vk_setup* s);

/* Halton(base) at index i >= 1, in [0, 1). */
static inline float ups_halton(uint32_t i, uint32_t base)
{
    float f = 1.0f, r = 0.0f;
    while (i > 0) { f /= (float)base; r += f * (float)(i % base); i /= base; }
    return r;
}
/* FSR 2's phase count for a ratio (ffxFsr2GetJitterPhaseCount). */
static inline uint32_t ups_jitter_phases(float ratio)
{
    const float n = 8.0f * ratio * ratio;
    return n < 1.0f ? 1u : (uint32_t)(n + 0.999f);
}

#ifdef __cplusplus
}
#endif

#endif
