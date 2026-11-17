/* FSR 3.1.4's upscaler behind the mod's pass (upscale_backend.h), through
 * AMD's FidelityFX SDK 1.1.4 component and Vulkan backend
 * (third_party/ffx_sdk, MIT, unedited; built with upscale_fsr3_compat.h
 * force-included). What the SDK gets from here:
 *   - the passes' SPIR-V and resource tables (shaders/upscale_fsr3_spv.h,
 *     gen_fsr3_spv.sh) through ffxGetPermutationBlobByIndex, in place of the
 *     SDK's shader-blob accessors and FidelityFX_SC.exe's headers;
 *   - the Vulkan functions it calls by name, through the port's own loader,
 *     with the device reported as 32-wide, no FP16, no extensions -- the
 *     variant the passes are built as (same as FSR 2, upscale_fsr2.cpp). */
#include "upscale_fsr3_compat.h"
#include "upscale_backend.h"
#include "shaders/upscale_fsr3_spv.h"

#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <ffx_shader_blobs.h>
#include <fsr3upscaler/ffx_fsr3upscaler_private.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

/* ---- the Vulkan functions the SDK's backend calls by name -------------------- */
static PFN_vkGetPhysicalDeviceProperties s_gpdp;
static PFN_vkGetPhysicalDeviceFeatures s_gpdf;
static PFN_vkGetPhysicalDeviceMemoryProperties s_gpdmp;
static PFN_vkCreateBuffer s_cb;
static PFN_vkGetDeviceProcAddr s_gdpa3;

VKAPI_ATTR void VKAPI_CALL ups3_vkGetPhysicalDeviceProperties(VkPhysicalDevice p, VkPhysicalDeviceProperties* out)
{
    s_gpdp(p, out);
}
VKAPI_ATTR void VKAPI_CALL ups3_vkGetPhysicalDeviceProperties2(VkPhysicalDevice p, VkPhysicalDeviceProperties2* out)
{
    s_gpdp(p, &out->properties);
    for (VkBaseOutStructure* s = (VkBaseOutStructure*)out->pNext; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES) {
            VkPhysicalDeviceSubgroupSizeControlProperties* c = (VkPhysicalDeviceSubgroupSizeControlProperties*)s;
            c->minSubgroupSize = c->maxSubgroupSize = 32;
            c->requiredSubgroupSizeStages = 0;
        }
    }
}
VKAPI_ATTR void VKAPI_CALL ups3_vkGetPhysicalDeviceFeatures(VkPhysicalDevice p, VkPhysicalDeviceFeatures* out)
{
    s_gpdf(p, out);
}
/* No optional feature: FP16 and ray tracing stay off. */
VKAPI_ATTR void VKAPI_CALL ups3_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2* out)
{
    (void)p;
    memset(&out->features, 0, sizeof out->features);
    for (VkBaseOutStructure* s = (VkBaseOutStructure*)out->pNext; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES) {
            VkPhysicalDeviceShaderFloat16Int8Features* f = (VkPhysicalDeviceShaderFloat16Int8Features*)s;
            f->shaderFloat16 = f->shaderInt8 = VK_FALSE;
        } else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR) {
            ((VkPhysicalDeviceAccelerationStructureFeaturesKHR*)s)->accelerationStructure = VK_FALSE;
        }
    }
}
VKAPI_ATTR void VKAPI_CALL ups3_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties* out)
{
    s_gpdmp(p, out);
}
/* None: every extension the backend would use needs enabling on the device. */
VKAPI_ATTR VkResult VKAPI_CALL ups3_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice p, const char* layer,
                                                                         uint32_t* n, VkExtensionProperties* out)
{
    (void)p; (void)layer; (void)out;
    *n = 0;
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL ups3_vkCreateBuffer(VkDevice d, const VkBufferCreateInfo* ci, const VkAllocationCallbacks* a,
                                                   VkBuffer* out)
{
    return s_cb ? s_cb(d, ci, a, out) : VK_ERROR_INITIALIZATION_FAILED;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ups3_vkGetDeviceProcAddr(VkDevice d, const char* name)
{
    /* VK_EXT_debug_utils is not enabled on the port's instance: the backend
     * checks for null before it labels or names anything. */
    if (name && strstr(name, "DebugUtils")) return nullptr;
    return s_gdpa3 ? s_gdpa3(d, name) : nullptr;
}

/* The frame-generation swap chain (FrameInterpolationSwapchainVK.cpp) is not
 * built: the backend only stores this in its interface. */
FfxErrorCode ffxSetFrameGenerationConfigToSwapchainVK(FfxFrameGenerationConfig const* config)
{
    (void)config;
    return FFX_ERROR_INVALID_ARGUMENT;
}

/* ---- the passes: one variant each (gen_fsr3_spv.sh) ----------------------------- */
FfxErrorCode ffxGetPermutationBlobByIndex(FfxEffect effect, FfxPass pass, FfxBindStage stage, uint32_t options,
                                          FfxShaderBlob* out)
{
    (void)stage;
    if (effect != FFX_EFFECT_FSR3UPSCALER || (uint32_t)pass >= 11u) return FFX_ERROR_INVALID_ARGUMENT;
    /* What is not built would be a different shader: say so once. */
    const uint32_t known = FSR3UPSCALER_SHADER_PERMUTATION_LOW_RES_MOTION_VECTORS |
                           FSR3UPSCALER_SHADER_PERMUTATION_ENABLE_SHARPENING;
    static int said;
    if ((options & ~known) && !said) {
        said = 1;
        fprintf(stderr, "[upscale] fsr3: permutation 0x%x asked for; only low-res vectors, LDR, plain depth are built\n", options);
    }
    const ups_fsr3_pass& p = ups_fsr3_passes[pass];
    const ups_fsr3_tab* t = p.t;   /* cb, srv, uav, srv buffer, uav buffer, sampler */
    const FfxShaderBlob b = {
        (const uint8_t*)p.spv, p.bytes,
        t[0].n, t[1].n, t[2].n, t[3].n, t[4].n, t[5].n, 0,
        (const char**)t[0].names, t[0].bind, t[0].count, t[0].space,
        (const char**)t[1].names, t[1].bind, t[1].count, t[1].space,
        (const char**)t[2].names, t[2].bind, t[2].count, t[2].space,
        (const char**)t[3].names, t[3].bind, t[3].count, t[3].space,
        (const char**)t[4].names, t[4].bind, t[4].count, t[4].space,
        (const char**)t[5].names, t[5].bind, t[5].count, t[5].space,
        nullptr, nullptr, nullptr, nullptr,
    };
    memcpy((void*)out, &b, sizeof b);
    return FFX_OK;
}
FfxErrorCode ffxIsWave64(FfxEffect effect, uint32_t options, bool& wave64)
{
    (void)effect; (void)options;
    wave64 = false;
    return FFX_OK;
}

/* ---- the backend ------------------------------------------------------------- */
/* The upscaler's context and, beside it on the same backend, the three
 * resources FSR 3.1 writes for whoever comes after it (frame generation):
 * dilated depth, dilated vectors, previous nearest depth -- the app owns
 * them (ffx_fsr3.cpp does the same with its shared-resources context). */
static struct {
    int ok, shared_ok;
    FfxFsr3UpscalerContext ctx;
    FfxInterface iface;
    uint32_t shared_id;
    FfxResourceInternal shared[3];
    int n_shared;
    void* scratch;
    uint32_t dw, dh, rw, rh;
    VkDeviceContext dc;
    ups_vk_dev dev;
    int want;
} s_f;

/* The passes use subgroup operations (SPIR-V 1.3): the instance asks for 1.1. */
static void fsr3_instance_setup(uint32_t* api, const char** ext, uint32_t* n, uint32_t cap, PFN_vkGetInstanceProcAddr gipa)
{
    (void)ext; (void)n; (void)cap; (void)gipa;
    if (*api < VK_API_VERSION_1_1) *api = VK_API_VERSION_1_1;
}

static int fsr3_probe(const ups_vk_dev* d, char* why)
{
    (void)d;
    why[0] = 0;
    return 1;   /* compute and the storage-image features upscale_vk.c asks for */
}

static void fsr3_destroy(void)
{
    if (s_f.ok) ffxFsr3UpscalerContextDestroy(&s_f.ctx);
    for (int i = 0; i < s_f.n_shared; i++) s_f.iface.fpDestroyResource(&s_f.iface, s_f.shared[i], s_f.shared_id);
    s_f.n_shared = 0;
    if (s_f.shared_ok) s_f.iface.fpDestroyBackendContext(&s_f.iface, s_f.shared_id);
    s_f.shared_ok = 0;
    free(s_f.scratch);
    s_f.scratch = nullptr;
    s_f.ok = 0;
}

static void fsr3_message(FfxMsgType type, const wchar_t* msg)
{
    char b[256];
    wcstombs(b, msg ? msg : L"", sizeof b - 1);
    b[sizeof b - 1] = 0;
    fprintf(stderr, "[upscale] fsr3 %s: %s\n", type == FFX_MESSAGE_TYPE_ERROR ? "error" : "warning", b);
}

static int fsr3_build(const ups_vk_dev* d, uint32_t dw, uint32_t dh, uint32_t rw, uint32_t rh)
{
    fsr3_destroy();
    s_gpdp = (PFN_vkGetPhysicalDeviceProperties)d->gipa(d->instance, "vkGetPhysicalDeviceProperties");
    s_gpdf = (PFN_vkGetPhysicalDeviceFeatures)d->gipa(d->instance, "vkGetPhysicalDeviceFeatures");
    s_gpdmp = (PFN_vkGetPhysicalDeviceMemoryProperties)d->gipa(d->instance, "vkGetPhysicalDeviceMemoryProperties");
    s_cb = (PFN_vkCreateBuffer)d->gdpa(d->device, "vkCreateBuffer");
    s_gdpa3 = d->gdpa;
    if (!s_gpdp || !s_gpdf || !s_gpdmp || !s_cb) return -1;
    s_f.dc = { d->device, d->phys, ups3_vkGetDeviceProcAddr };
    const size_t contexts = FFX_FSR3UPSCALER_CONTEXT_COUNT + 1;   /* + the shared resources' */
    const size_t bytes = ffxGetScratchMemorySizeVK(d->phys, contexts);
    s_f.scratch = calloc(1, bytes);
    if (!s_f.scratch) return -1;
    FfxFsr3UpscalerContextDescription cd;
    memset(&cd, 0, sizeof cd);
    if (ffxGetInterfaceVK(&s_f.iface, ffxGetDeviceVK(&s_f.dc), s_f.scratch, bytes, contexts) != FFX_OK ||
        s_f.iface.fpCreateBackendContext(&s_f.iface, FFX_EFFECT_SHAREDRESOURCES, nullptr, &s_f.shared_id) != FFX_OK) {
        fsr3_destroy();
        return -1;
    }
    s_f.shared_ok = 1;
    cd.backendInterface = s_f.iface;
    cd.maxRenderSize.width = rw; cd.maxRenderSize.height = rh;
    cd.maxUpscaleSize.width = dw; cd.maxUpscaleSize.height = dh;
    /* Low-resolution vectors without the jitter, plain 0..1 depth, LDR. */
    cd.flags = getenv("UPS3_AE") ? FFX_FSR3UPSCALER_ENABLE_AUTO_EXPOSURE : 0;
    if (getenv("PS3RECOMP_TU_FSR3_CHECK")) cd.flags |= FFX_FSR3UPSCALER_ENABLE_DEBUG_CHECKING;
    cd.fpMessage = fsr3_message;
    const FfxErrorCode e = ffxFsr3UpscalerContextCreate(&s_f.ctx, &cd);
    if (e != FFX_OK) {
        fprintf(stderr, "[upscale] fsr3: context for %ux%u failed (%d)\n", dw, dh, (int)e);
        free(s_f.scratch); s_f.scratch = nullptr;
        return -1;
    }
    s_f.ok = 1; s_f.dw = dw; s_f.dh = dh; s_f.rw = rw; s_f.rh = rh;
    FfxFsr3UpscalerSharedResourceDescriptions sd;
    memset(&sd, 0, sizeof sd);
    if (ffxFsr3UpscalerGetSharedResourceDescriptions(&s_f.ctx, &sd) != FFX_OK) { fsr3_destroy(); return -1; }
    /* Order: dilated depth, dilated vectors, previous nearest depth. */
    const FfxCreateResourceDescription* want[3] = { &sd.dilatedDepth, &sd.dilatedMotionVectors, &sd.reconstructedPrevNearestDepth };
    for (int i = 0; i < 3; i++) {
        if (s_f.iface.fpCreateResource(&s_f.iface, want[i], s_f.shared_id, &s_f.shared[i]) != FFX_OK) {
            fprintf(stderr, "[upscale] fsr3: shared resource %d failed\n", i);
            fsr3_destroy();
            return -1;
        }
        s_f.n_shared = i + 1;
    }
    fprintf(stderr, "[upscale] fsr3: FSR %d.%d.%d context for %ux%u\n", FFX_FSR3UPSCALER_VERSION_MAJOR,
            FFX_FSR3UPSCALER_VERSION_MINOR, FFX_FSR3UPSCALER_VERSION_PATCH, dw, dh);
    return 0;
}

/* The context is made at the first dispatch: its internal images are sized by
 * the render size (maxRenderSize), which create() does not know. */
static int fsr3_create(const ups_vk_dev* d, uint32_t dw, uint32_t dh)
{
    fsr3_destroy();
    s_f.dev = *d; s_f.dw = dw; s_f.dh = dh; s_f.want = 1;
    return 0;
}

static FfxResource fsr3_res(const ups_img& i, const wchar_t* name, FfxResourceStates st)
{
    if (!i.image) return ffxGetResourceVK(nullptr, FfxResourceDescription{}, name, st);
    VkImageCreateInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = i.format;
    ci.extent = { i.w, i.h, 1 };
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.usage = st == FFX_RESOURCE_STATE_UNORDERED_ACCESS ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT;
    return ffxGetResourceVK((void*)i.image, ffxGetImageResourceDescriptionVK(i.image, ci), name, st);
}

static int fsr3_dispatch(const ups_dispatch* p)
{
    if (s_f.want && (!s_f.ok || s_f.rw != p->render_w || s_f.rh != p->render_h)) {
        const ups_vk_dev dv = s_f.dev;
        const uint32_t dw = s_f.dw, dh = s_f.dh;
        if (fsr3_build(&dv, dw, dh, p->render_w, p->render_h)) { s_f.want = 0; return -1; }
        s_f.dev = dv; s_f.want = 1;
    }
    if (!s_f.ok) return -1;
    FfxFsr3UpscalerDispatchDescription dd;
    memset(&dd, 0, sizeof dd);
    dd.commandList = ffxGetCommandListVK(p->cb);
    /* GENERIC_READ is GENERAL to the backend, which is where the mod keeps them. */
    dd.color = fsr3_res(p->color, L"FSR3_InputColor", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.depth = fsr3_res(p->depth, L"FSR3_InputDepth", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.motionVectors = fsr3_res(p->motion, L"FSR3_InputMotionVectors", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.reactive = fsr3_res(p->reactive, L"FSR3_InputReactiveMap", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.exposure = fsr3_res(ups_img{}, L"FSR3_InputExposure", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.transparencyAndComposition = fsr3_res(ups_img{}, L"FSR3_TransparencyAndCompositionMap", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.output = fsr3_res(p->output, L"FSR3_OutputUpscaledColor", FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dd.dilatedDepth = s_f.iface.fpGetResource(&s_f.iface, s_f.shared[0]);
    dd.dilatedMotionVectors = s_f.iface.fpGetResource(&s_f.iface, s_f.shared[1]);
    dd.reconstructedPrevNearestDepth = s_f.iface.fpGetResource(&s_f.iface, s_f.shared[2]);
    dd.jitterOffset.x = p->jitter_x;
    dd.jitterOffset.y = p->jitter_y;
    if (getenv("UPS3_JX")) { dd.jitterOffset.x *= (float)atof(getenv("UPS3_JX")); dd.jitterOffset.y *= (float)atof(getenv("UPS3_JY")); }
    dd.motionVectorScale.x = p->mv_scale_x;
    dd.motionVectorScale.y = p->mv_scale_y;
    dd.renderSize.width = p->render_w;
    dd.renderSize.height = p->render_h;
    dd.upscaleSize.width = p->output.w;
    dd.upscaleSize.height = p->output.h;
    dd.enableSharpening = p->sharpness > 0.0f;
    dd.sharpness = p->sharpness;
    dd.frameTimeDelta = p->dt_ms > 0.0f && p->dt_ms < 200.0f ? p->dt_ms : 16.7f;
    dd.preExposure = 1.0f;
    dd.reset = p->reset != 0;
    dd.cameraNear = p->near_z > 0.0f ? p->near_z : 0.1f;
    dd.cameraFar = p->far_z > dd.cameraNear ? p->far_z : 10000.0f;
    dd.cameraFovAngleVertical = p->fov_y > 0.0f ? p->fov_y : 1.0f;
    dd.viewSpaceToMetersFactor = 1.0f;
    static int dbg = -1;   /* PS3RECOMP_TU_FSR3_DEBUG=1: the SDK's own debug view in the output */
    if (dbg < 0) dbg = getenv("PS3RECOMP_TU_FSR3_DEBUG") != nullptr;
    dd.flags = dbg ? FFX_FSR3UPSCALER_DISPATCH_DRAW_DEBUG_VIEW : 0;
    const FfxErrorCode e = ffxFsr3UpscalerContextDispatch(&s_f.ctx, &dd);
    if (e != FFX_OK) {
        static int n;
        if (n++ < 8) fprintf(stderr, "[upscale] fsr3: dispatch failed (%d)\n", (int)e);
        return -1;
    }
    return 0;
}

static void fsr3_release(void) { fsr3_destroy(); s_f.want = 0; }

extern "C" const ups_backend ups_backend_fsr3 = {
    "FSR 3.1", fsr3_instance_setup, nullptr, fsr3_probe, fsr3_create, fsr3_dispatch, fsr3_release,
};
