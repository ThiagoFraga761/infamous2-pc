/* DLSS Super Resolution behind the mod's pass (upscale_backend.h), through
 * NVIDIA NGX for Vulkan. Built only with the player's own DLSS SDK
 * (CMake -DINFAMOUS_UPSCALE_DLSS_SDK=<dir with include/ and lib/>, which
 * defines UPS_HAVE_DLSS); nothing of NVIDIA's is in this repository. At run
 * time NGX finds the model (nvngx_dlss) the driver or the SDK installed; it
 * runs only on an NVIDIA RTX GPU, so anywhere else the probe says why and the
 * mod stays on FSR 2.
 *
 *   instance/device setup  NVSDK_NGX_VULKAN_RequiredExtensions, only on an
 *                          NVIDIA device (the extensions are NVIDIA's)
 *   probe                  vendor 0x10DE, NGX init, SuperSampling.Available
 *   create / dispatch      NGX_VULKAN_CREATE_DLSS_EXT on the first frame's
 *                          command buffer, NGX_VULKAN_EVALUATE_DLSS_EXT after
 */
#include "upscale_backend.h"

#include <cstdio>
#include <cstring>

#ifndef UPS_HAVE_DLSS

static int dlss_probe(const ups_vk_dev*, char* why)
{
    snprintf(why, 96, "not in this build (configure with -DINFAMOUS_UPSCALE_DLSS_SDK=<sdk>)");
    return 0;
}
static int dlss_create(const ups_vk_dev*, uint32_t, uint32_t) { return -1; }
static int dlss_dispatch(const ups_dispatch*) { return -1; }
static void dlss_destroy(void) {}
extern "C" const ups_backend ups_backend_dlss = { "DLSS", nullptr, nullptr, dlss_probe, dlss_create, dlss_dispatch, dlss_destroy };

#else

#include <nvsdk_ngx_vk.h>
#include <nvsdk_ngx_helpers_vk.h>

/* Any id works for development builds; a shipping title gets one from NVIDIA. */
#define UPS_NGX_APP_ID 0x1F2E3D4Cull

static struct {
    int inited, created;
    NVSDK_NGX_Parameter* params;
    NVSDK_NGX_Handle* feature;
    VkDevice device;
    uint32_t dw, dh;
    uint32_t rw, rh;   /* the render size the feature was made for */
    PFN_vkGetDeviceProcAddr gdpa;
    PFN_vkCmdPipelineBarrier barrier;
} s_d;

static bool is_nvidia(VkPhysicalDevice phys, VkInstance inst, PFN_vkGetInstanceProcAddr gipa)
{
    auto gp = (PFN_vkGetPhysicalDeviceProperties)gipa(inst, "vkGetPhysicalDeviceProperties");
    if (!gp || !phys) return false;
    VkPhysicalDeviceProperties p;
    gp(phys, &p);
    return p.vendorID == 0x10DEu;
}

static void add_ext(const char* e, const char** ext, uint32_t* n, uint32_t cap)
{
    for (uint32_t i = 0; i < *n; i++) if (!strcmp(ext[i], e)) return;
    if (*n < cap) ext[(*n)++] = e;
}

/* Which GPU is not known yet: the extensions NGX lists are asked for only
 * when the instance can report every one of them. */
static void dlss_instance_setup(uint32_t* api, const char** ext, uint32_t* n, uint32_t cap, PFN_vkGetInstanceProcAddr gipa)
{
    unsigned ni = 0, nd = 0;
    const char** ie = nullptr;
    const char** de = nullptr;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_RequiredExtensions(&ni, &ie, &nd, &de))) return;
    auto en = (PFN_vkEnumerateInstanceExtensionProperties)gipa(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
    VkExtensionProperties have[256];
    uint32_t nh = 256;
    if (!en || en(nullptr, &nh, have) < 0) return;
    for (unsigned i = 0; i < ni; i++) {
        bool found = false;
        for (uint32_t j = 0; j < nh && !found; j++) found = !strcmp(have[j].extensionName, ie[i]);
        if (!found) return;
    }
    for (unsigned i = 0; i < ni; i++) add_ext(ie[i], ext, n, cap);
    if (*api < VK_API_VERSION_1_1) *api = VK_API_VERSION_1_1;
}

static void dlss_device_setup(VkPhysicalDevice phys, VkInstance inst, PFN_vkGetInstanceProcAddr gipa,
                              const char** ext, uint32_t* n, uint32_t cap)
{
    if (!is_nvidia(phys, inst, gipa)) return;
    unsigned ni = 0, nd = 0;
    const char** ie = nullptr;
    const char** de = nullptr;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_RequiredExtensions(&ni, &ie, &nd, &de))) return;
    for (unsigned i = 0; i < nd; i++) add_ext(de[i], ext, n, cap);
}

static int dlss_probe(const ups_vk_dev* d, char* why)
{
    if (!is_nvidia(d->phys, d->instance, d->gipa)) { snprintf(why, 96, "not an NVIDIA GPU (DLSS needs an RTX card)"); return 0; }
    if (!s_d.inited) {
        const NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init(UPS_NGX_APP_ID, L".", d->instance, d->phys, d->device,
                                                         d->gipa, d->gdpa);
        if (NVSDK_NGX_FAILED(r)) { snprintf(why, 96, "NGX init failed (0x%08X): driver too old?", (unsigned)r); return 0; }
        s_d.inited = 1;
        s_d.device = d->device;
        s_d.gdpa = d->gdpa;
        if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetCapabilityParameters(&s_d.params))) {
            snprintf(why, 96, "NGX has no capability parameters");
            return 0;
        }
    }
    int avail = 0;
    if (!s_d.params || NVSDK_NGX_FAILED(s_d.params->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &avail)) || !avail) {
        snprintf(why, 96, "NGX reports no DLSS on this GPU/driver (nvngx_dlss missing?)");
        return 0;
    }
    why[0] = 0;
    return 1;
}

static void dlss_release(void)
{
    if (s_d.feature) { NVSDK_NGX_VULKAN_ReleaseFeature(s_d.feature); s_d.feature = nullptr; }
    s_d.created = 0;
}

static int dlss_create(const ups_vk_dev* d, uint32_t dw, uint32_t dh)
{
    char why[96];
    if (!dlss_probe(d, why)) { fprintf(stderr, "[upscale] dlss: %s\n", why); return -1; }
    dlss_release();
    s_d.dw = dw; s_d.dh = dh;   /* the feature itself is made on the first frame's command buffer */
    return 0;
}

static NVSDK_NGX_Resource_VK dlss_res(const ups_img& i, bool rw)
{
    const VkImageSubresourceRange r = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return NVSDK_NGX_Create_ImageView_Resource_VK(i.view, i.image, r, i.format, i.w, i.h, rw);
}

static int dlss_dispatch(const ups_dispatch* p)
{
    if (!s_d.inited || !s_d.params) return -1;
    if (s_d.created && (s_d.rw != p->render_w || s_d.rh != p->render_h)) dlss_release();
    if (!s_d.created) {
        NVSDK_NGX_DLSS_Create_Params cp;
        memset(&cp, 0, sizeof cp);
        cp.Feature.InWidth = p->render_w; cp.Feature.InHeight = p->render_h;
        cp.Feature.InTargetWidth = s_d.dw; cp.Feature.InTargetHeight = s_d.dh;
        cp.Feature.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_MaxQuality;
        cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        const NVSDK_NGX_Result r = NGX_VULKAN_CREATE_DLSS_EXT(p->cb, 1, 1, &s_d.feature, s_d.params, &cp);
        if (NVSDK_NGX_FAILED(r)) { fprintf(stderr, "[upscale] dlss: feature creation failed (0x%08X)\n", (unsigned)r); return -1; }
        s_d.created = 1; s_d.rw = p->render_w; s_d.rh = p->render_h;
        fprintf(stderr, "[upscale] dlss: %ux%u -> %ux%u\n", p->render_w, p->render_h, s_d.dw, s_d.dh);
    }
    /* Inputs read-only, as every backend leaves them (upscale_backend.h). */
    if (!s_d.barrier) s_d.barrier = (PFN_vkCmdPipelineBarrier)s_d.gdpa(s_d.device, "vkCmdPipelineBarrier");
    if (s_d.barrier) {
        VkImageMemoryBarrier b[3];
        const VkImage im[3] = { p->color.image, p->depth.image, p->motion.image };
        for (int i = 0; i < 3; i++) {
            memset(&b[i], 0, sizeof b[i]);
            b[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b[i].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            b[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            b[i].oldLayout = VK_IMAGE_LAYOUT_GENERAL; b[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b[i].srcQueueFamilyIndex = b[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b[i].image = im[i];
            b[i].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        }
        s_d.barrier(p->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 3, b);
    }
    NVSDK_NGX_Resource_VK color = dlss_res(p->color, false), out = dlss_res(p->output, true);
    NVSDK_NGX_Resource_VK depth = dlss_res(p->depth, false), mv = dlss_res(p->motion, false);
    NVSDK_NGX_VK_DLSS_Eval_Params ep;
    memset(&ep, 0, sizeof ep);
    ep.Feature.pInColor = &color;
    ep.Feature.pInOutput = &out;
    ep.Feature.InSharpness = p->sharpness;
    ep.pInDepth = &depth;
    ep.pInMotionVectors = &mv;
    /* DLSS wants the offset of the sample from the pixel centre, the same
     * convention FSR 2 takes. */
    ep.InJitterOffsetX = p->jitter_x;
    ep.InJitterOffsetY = p->jitter_y;
    ep.InRenderSubrectDimensions.Width = p->render_w;
    ep.InRenderSubrectDimensions.Height = p->render_h;
    ep.InReset = p->reset;
    ep.InMVScaleX = p->mv_scale_x;
    ep.InMVScaleY = p->mv_scale_y;
    ep.InFrameTimeDeltaInMsec = p->dt_ms;
    const NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSS_EXT(p->cb, s_d.feature, s_d.params, &ep);
    if (NVSDK_NGX_FAILED(r)) {
        static int n;
        if (n++ < 8) fprintf(stderr, "[upscale] dlss: evaluate failed (0x%08X)\n", (unsigned)r);
        return -1;
    }
    return 0;
}

static void dlss_destroy(void)
{
    dlss_release();
    if (s_d.params) { NVSDK_NGX_VULKAN_DestroyParameters(s_d.params); s_d.params = nullptr; }
    if (s_d.inited) { NVSDK_NGX_VULKAN_Shutdown1(s_d.device); s_d.inited = 0; }
}

extern "C" const ups_backend ups_backend_dlss = {
    "DLSS", dlss_instance_setup, dlss_device_setup, dlss_probe, dlss_create, dlss_dispatch, dlss_destroy,
};

#endif
