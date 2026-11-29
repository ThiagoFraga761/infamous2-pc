/* An upscaler behind the mod's present-chain pass (upscale_vk.c): FSR 2
 * (upscale_fsr2.cpp), DLSS (upscale_dlss.cpp), XeSS (upscale_xess.c). Each
 * takes the same inputs, all images the mod owns in GENERAL layout:
 *   colour   the frame as drawn (render size, LDR, jittered)
 *   depth    R32_SFLOAT, D3D-style 0 near .. 1 far (upscale_mv.comp)
 *   motion   RG16F, previous minus current position in UV units, no jitter
 *   output   the window rect's size, storage + sampled + transfer src
 * and records into the window's command buffer. It leaves the three inputs
 * in SHADER_READ_ONLY_OPTIMAL (what FSR 2's own backend does) and the output
 * in GENERAL. */
#ifndef UPSCALE_BACKEND_H
#define UPSCALE_BACKEND_H

#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ups_vk_dev {
    VkInstance instance;
    VkPhysicalDevice phys;
    VkDevice device;
    uint32_t queue_family;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkGetDeviceProcAddr gdpa;
} ups_vk_dev;

typedef struct ups_img { VkImage image; VkImageView view; VkFormat format; uint32_t w, h; } ups_img;

typedef struct ups_dispatch {
    VkCommandBuffer cb;
    ups_img color, depth, motion, output;
    ups_img reactive;                /* optional (image 0: none): R8, 1 = do not trust the history here */
    uint32_t render_w, render_h;     /* the part of the inputs that holds the frame */
    float jitter_x, jitter_y;        /* render pixels, what the draws were offset by */
    float mv_scale_x, mv_scale_y;    /* motion * scale = pixels */
    float near_z, far_z, fov_y;
    float sharpness;                 /* 0..1, 0 off */
    float dt_ms;
    int reset;
} ups_dispatch;

typedef struct ups_backend {
    const char* name;
    /* Before vkCreateInstance / vkCreateDevice: what it needs added (may be NULL). */
    void (*instance_setup)(uint32_t* api, const char** ext, uint32_t* n, uint32_t cap, PFN_vkGetInstanceProcAddr gipa);
    void (*device_setup)(VkPhysicalDevice phys, VkInstance inst, PFN_vkGetInstanceProcAddr gipa,
                         const char** ext, uint32_t* n, uint32_t cap);
    /* 1 it can run on this device; *why says why not (<= 95 chars). */
    int  (*probe)(const ups_vk_dev* d, char* why);
    /* For display w x h; render up to that. 0 on success. */
    int  (*create)(const ups_vk_dev* d, uint32_t display_w, uint32_t display_h);
    int  (*dispatch)(const ups_dispatch* p);
    void (*destroy)(void);
    /* Optional, last so the other backends' initializers need not name it: the
     * device about to be created, with its core features (have -> want) and a
     * pNext chain (*pnext, kept alive by the backend) as well as extensions.
     * Runs after device_setup. FSR 4 uses it for the Vulkan 1.1-1.3 features
     * AMD's compute shaders declare. */
    void (*device_features)(VkPhysicalDevice phys, VkInstance inst, PFN_vkGetInstanceProcAddr gipa,
                            const VkPhysicalDeviceFeatures* have, VkPhysicalDeviceFeatures* want,
                            const char** ext, uint32_t* n, uint32_t cap, void** pnext);
} ups_backend;

extern const ups_backend ups_backend_fsr2;   /* NULL-able through UPS_HAVE_* below */
extern const ups_backend ups_backend_fsr3;
extern const ups_backend ups_backend_fsr4;
extern const ups_backend ups_backend_dlss;
extern const ups_backend ups_backend_xess;

#ifdef __cplusplus
}
#endif

#endif
