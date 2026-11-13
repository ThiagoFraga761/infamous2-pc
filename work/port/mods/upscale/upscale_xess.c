/* Intel XeSS Super Resolution behind the mod's pass (upscale_backend.h),
 * through XeSS's Vulkan API. Built only with the player's own XeSS SDK
 * headers (CMake -DINFAMOUS_UPSCALE_XESS_SDK=<dir with inc/xess>, which
 * defines UPS_HAVE_XESS); the library itself (libxess.dll, or a libxess.so
 * where one exists -- Intel ships XeSS for Windows) is loaded at run time
 * from the system or PS3RECOMP_TU_XESS_LIB. Nothing of Intel's is in this
 * repository. XeSS runs on any GPU with DP4a (an Arc gets its XMX path), so
 * where it is missing the probe says the library is not there. */
#include "upscale_backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef UPS_HAVE_XESS

static int xess_probe(const ups_vk_dev* d, char* why)
{
    (void)d;
    snprintf(why, 96, "not in this build (configure with -DINFAMOUS_UPSCALE_XESS_SDK=<sdk>)");
    return 0;
}
static int xess_create(const ups_vk_dev* d, uint32_t w, uint32_t h) { (void)d; (void)w; (void)h; return -1; }
static int xess_dispatch(const ups_dispatch* p) { (void)p; return -1; }
static void xess_destroy(void) {}
const ups_backend ups_backend_xess = { "XeSS", NULL, NULL, xess_probe, xess_create, xess_dispatch, xess_destroy };

#else

#include <stdbool.h>
#include <xess/xess.h>
#include <xess/xess_vk.h>
#ifdef _WIN32
#include <windows.h>
#define UPS_DLOPEN(n) ((void*)LoadLibraryA(n))
#define UPS_DLSYM(h, n) ((void*)GetProcAddress((HMODULE)(h), n))
#define UPS_XESS_LIB "libxess.dll"
#else
#include <dlfcn.h>
#define UPS_DLOPEN(n) dlopen(n, RTLD_NOW | RTLD_LOCAL)
#define UPS_DLSYM(h, n) dlsym(h, n)
#define UPS_XESS_LIB "libxess.so"
#endif

#define XESS_FNS(X) \
    X(xessGetVersion) X(xessVKGetRequiredInstanceExtensions) X(xessVKGetRequiredDeviceExtensions) \
    X(xessVKCreateContext) X(xessVKInit) X(xessVKExecute) X(xessDestroyContext) X(xessSetVelocityScale)
#define XESS_DECL(n) static __typeof__(&n) p_##n;
XESS_FNS(XESS_DECL)

static struct {
    void* lib;
    int loaded;        /* 1 ok, -1 tried and failed */
    char why[96];
    xess_context_handle_t ctx;
    int inited;
    uint32_t dw, dh;
    VkDevice device;
    PFN_vkCmdPipelineBarrier barrier;
} s_x;

static int xess_load(void)
{
    if (s_x.loaded) return s_x.loaded > 0;
    s_x.loaded = -1;
    const char* name = getenv("PS3RECOMP_TU_XESS_LIB");
    s_x.lib = UPS_DLOPEN(name && *name ? name : UPS_XESS_LIB);
    if (!s_x.lib) { snprintf(s_x.why, sizeof s_x.why, "%s not found (Intel ships XeSS for Windows)", name ? name : UPS_XESS_LIB); return 0; }
#define XESS_LOAD(n) if (!(p_##n = (__typeof__(&n))UPS_DLSYM(s_x.lib, #n))) { snprintf(s_x.why, sizeof s_x.why, "the library has no %s", #n); return 0; }
    XESS_FNS(XESS_LOAD)
    xess_version_t v;
    if (p_xessGetVersion(&v) == XESS_RESULT_SUCCESS)
        fprintf(stderr, "[upscale] xess: library %u.%u.%u\n", v.major, v.minor, v.patch);
    s_x.loaded = 1;
    return 1;
}

static void add_ext(const char* e, const char** ext, uint32_t* n, uint32_t cap)
{
    for (uint32_t i = 0; i < *n; i++) if (!strcmp(ext[i], e)) return;
    if (*n < cap) ext[(*n)++] = e;
}

static void xess_instance_setup(uint32_t* api, const char** ext, uint32_t* n, uint32_t cap, PFN_vkGetInstanceProcAddr gipa)
{
    (void)gipa;
    if (!xess_load()) return;
    uint32_t ne = 0, ver = 0;
    const char* const* e = NULL;
    if (p_xessVKGetRequiredInstanceExtensions(&ne, &e, &ver) != XESS_RESULT_SUCCESS) return;
    for (uint32_t i = 0; i < ne; i++) add_ext(e[i], ext, n, cap);
    if (*api < ver) *api = ver;
}

static void xess_device_setup(VkPhysicalDevice phys, VkInstance inst, PFN_vkGetInstanceProcAddr gipa,
                              const char** ext, uint32_t* n, uint32_t cap)
{
    (void)gipa;
    if (!xess_load()) return;
    uint32_t ne = 0;
    const char* const* e = NULL;
    if (p_xessVKGetRequiredDeviceExtensions(inst, phys, &ne, &e) != XESS_RESULT_SUCCESS) return;
    for (uint32_t i = 0; i < ne; i++) add_ext(e[i], ext, n, cap);
    /* Its feature chain (xessVKGetRequiredDeviceFeatures) needs the device
     * created through VkPhysicalDeviceFeatures2, which the port does not do:
     * XeSS's own fallbacks cover the DP4a path without it. */
}

static int xess_probe(const ups_vk_dev* d, char* why)
{
    (void)d;
    if (!xess_load()) { snprintf(why, 96, "%s", s_x.why); return 0; }
    why[0] = 0;
    return 1;
}

static void xess_destroy(void)
{
    if (s_x.ctx) p_xessDestroyContext(s_x.ctx);
    s_x.ctx = NULL;
    s_x.inited = 0;
}

static int xess_create(const ups_vk_dev* d, uint32_t dw, uint32_t dh)
{
    if (!xess_load()) return -1;
    xess_destroy();
    if (p_xessVKCreateContext(d->instance, d->phys, d->device, &s_x.ctx) != XESS_RESULT_SUCCESS) {
        fprintf(stderr, "[upscale] xess: no context\n");
        return -1;
    }
    xess_vk_init_params_t ip;
    memset(&ip, 0, sizeof ip);
    ip.outputResolution.x = dw; ip.outputResolution.y = dh;
    ip.qualitySetting = XESS_QUALITY_SETTING_QUALITY;
    ip.initFlags = XESS_INIT_FLAG_LDR_INPUT_COLOR;
    const xess_result_t r = p_xessVKInit(s_x.ctx, &ip);
    if (r != XESS_RESULT_SUCCESS) { fprintf(stderr, "[upscale] xess: init failed (%d)\n", (int)r); xess_destroy(); return -1; }
    s_x.inited = 1; s_x.dw = dw; s_x.dh = dh; s_x.device = d->device;
    s_x.barrier = (PFN_vkCmdPipelineBarrier)d->gdpa(d->device, "vkCmdPipelineBarrier");
    return 0;
}

static xess_vk_image_view_info xess_img(const ups_img* i)
{
    xess_vk_image_view_info v;
    memset(&v, 0, sizeof v);
    v.imageView = i->view; v.image = i->image; v.format = i->format; v.width = i->w; v.height = i->h;
    v.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    v.subresourceRange.levelCount = 1; v.subresourceRange.layerCount = 1;
    return v;
}

static int xess_dispatch(const ups_dispatch* p)
{
    if (!s_x.inited || !s_x.barrier) return -1;
    /* Its inputs in SHADER_READ_ONLY_OPTIMAL (the mod rewrites them from
     * UNDEFINED next frame), the output in GENERAL. */
    VkImageMemoryBarrier b[3];
    const VkImage im[3] = { p->color.image, p->depth.image, p->motion.image };
    for (int i = 0; i < 3; i++)
        b[i] = (VkImageMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = im[i], .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    s_x.barrier(p->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 3, b);
    p_xessSetVelocityScale(s_x.ctx, p->mv_scale_x, p->mv_scale_y);
    xess_vk_execute_params_t ep;
    memset(&ep, 0, sizeof ep);
    ep.colorTexture = xess_img(&p->color);
    ep.velocityTexture = xess_img(&p->motion);
    ep.depthTexture = xess_img(&p->depth);
    ep.outputTexture = xess_img(&p->output);
    ep.jitterOffsetX = p->jitter_x;
    ep.jitterOffsetY = p->jitter_y;
    ep.exposureScale = 1.0f;
    ep.resetHistory = p->reset ? 1u : 0u;
    ep.inputWidth = p->render_w;
    ep.inputHeight = p->render_h;
    const xess_result_t r = p_xessVKExecute(s_x.ctx, p->cb, &ep);
    if (r != XESS_RESULT_SUCCESS) {
        static int n;
        if (n++ < 8) fprintf(stderr, "[upscale] xess: execute failed (%d)\n", (int)r);
        return -1;
    }
    return 0;
}

const ups_backend ups_backend_xess = {
    "XeSS", xess_instance_setup, xess_device_setup, xess_probe, xess_create, xess_dispatch, xess_destroy,
};

#endif
