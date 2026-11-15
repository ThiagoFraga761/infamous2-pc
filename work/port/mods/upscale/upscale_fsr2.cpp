/* FSR 2.2.1 behind the mod's pass (upscale_backend.h), through AMD's own API
 * and Vulkan backend (third_party/fsr2, MIT, unedited; built with
 * upscale_fsr2_compat.h force-included). What the SDK gets from here:
 *   - the passes' SPIR-V and resource tables (upscale_fsr2_spv.h, gen_spv.sh)
 *     in place of the permutation headers FidelityFX_SC.exe would make;
 *   - the five instance functions it calls by name, through the port's own
 *     loader; the device as reported for 32-wide subgroups and no FP16 or
 *     extensions, so it never asks for a pipeline feature the port's device
 *     was not created with (the passes are built for that: gen_spv.sh). */
#include "upscale_fsr2_compat.h"
#include "upscale_backend.h"
#include "shaders/upscale_fsr2_spv.h"

#include "third_party/fsr2/ffx_fsr2.h"
#include "third_party/fsr2/vk/ffx_fsr2_vk.h"
#include "third_party/fsr2/vk/shaders/ffx_fsr2_shaders_vk.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

/* ---- the instance functions FSR 2's backend calls by name ------------------ */
static PFN_vkGetPhysicalDeviceProperties s_gpdp;
static PFN_vkGetPhysicalDeviceMemoryProperties s_gpdmp;
static PFN_vkGetDeviceProcAddr s_gdpa;

extern "C" {
VKAPI_ATTR void VKAPI_CALL ups_vkGetPhysicalDeviceProperties(VkPhysicalDevice p, VkPhysicalDeviceProperties* out)
{
    s_gpdp(p, out);
}
/* The base properties, and a 32-wide subgroup with no size control: FSR 2
 * then takes the passes without the Lanczos table or forced wave64, the only
 * ones built. */
VKAPI_ATTR void VKAPI_CALL ups_vkGetPhysicalDeviceProperties2(VkPhysicalDevice p, VkPhysicalDeviceProperties2* out)
{
    s_gpdp(p, &out->properties);
    for (VkBaseOutStructure* s = (VkBaseOutStructure*)out->pNext; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES)
            ((VkPhysicalDeviceVulkan11Properties*)s)->subgroupSize = 32;
        else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES) {
            VkPhysicalDeviceSubgroupSizeControlProperties* c = (VkPhysicalDeviceSubgroupSizeControlProperties*)s;
            c->minSubgroupSize = c->maxSubgroupSize = 32;
            c->requiredSubgroupSizeStages = 0;
        }
    }
}
/* No optional feature: FP16 and ray tracing stay off. */
VKAPI_ATTR void VKAPI_CALL ups_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2* out)
{
    (void)p;
    memset(&out->features, 0, sizeof out->features);
    for (VkBaseOutStructure* s = (VkBaseOutStructure*)out->pNext; s; s = s->pNext) {
        VkBaseOutStructure* next = s->pNext;
        const VkStructureType t = s->sType;
        if (t == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES) {
            VkPhysicalDeviceShaderFloat16Int8Features* f = (VkPhysicalDeviceShaderFloat16Int8Features*)s;
            f->shaderFloat16 = f->shaderInt8 = VK_FALSE;
        } else if (t == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR) {
            ((VkPhysicalDeviceAccelerationStructureFeaturesKHR*)s)->accelerationStructure = VK_FALSE;
        }
        s->pNext = next;
    }
}
VKAPI_ATTR void VKAPI_CALL ups_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties* out)
{
    s_gpdmp(p, out);
}
/* None: the backend reads only what it may use from this list, and every
 * one of those would need enabling on the device. */
VKAPI_ATTR VkResult VKAPI_CALL ups_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice p, const char* layer,
                                                                        uint32_t* n, VkExtensionProperties* out)
{
    (void)p; (void)layer; (void)out;
    *n = 0;
    return VK_SUCCESS;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ups_vkGetDeviceProcAddr(VkDevice d, const char* name)
{
    return s_gdpa ? s_gdpa(d, name) : nullptr;
}

/* ffx_assert.cpp is Windows-only (OutputDebugString). */
bool ffxAssertReport(const char* file, int32_t line, const char* condition, const char* msg)
{
    fprintf(stderr, "[upscale] fsr2 assert %s:%d %s %s\n", file ? file : "?", (int)line,
            condition ? condition : "", msg ? msg : "");
    return true;
}
void ffxAssertSetPrintingCallback(FfxAssertCallback) {}

/* ---- the passes: one variant each (gen_spv.sh) ------------------------------ */
#define UPS_BLOB(n, N) Fsr2ShaderBlobVK{ (const uint8_t*)ups_fsr2_##n##_spv, (uint32_t)sizeof ups_fsr2_##n##_spv, \
    UPS_FSR2_##N##_COUNTS, ups_fsr2_##n##_uav_names, ups_fsr2_##n##_uav_bind, \
    ups_fsr2_##n##_srv_names, ups_fsr2_##n##_srv_bind, ups_fsr2_##n##_cb_names, ups_fsr2_##n##_cb_bind }

Fsr2ShaderBlobVK fsr2GetPermutationBlobByIndexVK(FfxFsr2Pass pass, uint32_t options)
{
    /* What FSR 2 asks for and is not built would be a different shader: say so once. */
    const uint32_t known = FSR2_SHADER_PERMUTATION_LOW_RES_MOTION_VECTORS | FSR2_SHADER_PERMUTATION_ENABLE_SHARPENING |
                           FSR2_SHADER_PERMUTATION_ALLOW_FP16 | FSR2_SHADER_PERMUTATION_FORCE_WAVE64;
    static int said;
    if ((options & ~known) && !said) {
        said = 1;
        fprintf(stderr, "[upscale] fsr2: permutation 0x%x asked for; only low-res vectors, LDR, plain depth are built\n", options);
    }
    switch (pass) {
    case FFX_FSR2_PASS_DEPTH_CLIP: return UPS_BLOB(depth_clip, DEPTH_CLIP);
    case FFX_FSR2_PASS_RECONSTRUCT_PREVIOUS_DEPTH: return UPS_BLOB(reconstruct_previous_depth, RECONSTRUCT_PREVIOUS_DEPTH);
    case FFX_FSR2_PASS_LOCK: return UPS_BLOB(lock, LOCK);
    case FFX_FSR2_PASS_ACCUMULATE: return UPS_BLOB(accumulate, ACCUMULATE);
    case FFX_FSR2_PASS_ACCUMULATE_SHARPEN: return UPS_BLOB(accumulate_sharpen, ACCUMULATE_SHARPEN);
    case FFX_FSR2_PASS_RCAS: return UPS_BLOB(rcas, RCAS);
    case FFX_FSR2_PASS_COMPUTE_LUMINANCE_PYRAMID: return UPS_BLOB(compute_luminance_pyramid, COMPUTE_LUMINANCE_PYRAMID);
    case FFX_FSR2_PASS_GENERATE_REACTIVE: return UPS_BLOB(autogen_reactive, AUTOGEN_REACTIVE);
    case FFX_FSR2_PASS_TCR_AUTOGENERATE: return UPS_BLOB(tcr_autogen, TCR_AUTOGEN);
    default: break;
    }
    return Fsr2ShaderBlobVK{};
}
} /* extern "C" */

/* ---- the backend ----------------------------------------------------------- */
static struct {
    int ok;
    FfxFsr2Context ctx;
    void* scratch;
    uint32_t dw, dh;
    VkDevice device;
} s_f;

static int fsr2_probe(const ups_vk_dev* d, char* why)
{
    (void)d;
    why[0] = 0;
    return 1;   /* compute shaders and the two storage-image features (upscale_vk.c asks for them) */
}

static void fsr2_destroy(void)
{
    if (s_f.ok) ffxFsr2ContextDestroy(&s_f.ctx);
    free(s_f.scratch);
    s_f.scratch = nullptr;
    s_f.ok = 0;
}

static void fsr2_message(FfxFsr2MsgType type, const wchar_t* msg)
{
    char b[256];
    wcstombs(b, msg ? msg : L"", sizeof b - 1);
    b[sizeof b - 1] = 0;
    fprintf(stderr, "[upscale] fsr2 %s: %s\n", type == FFX_FSR2_MESSAGE_TYPE_ERROR ? "error" : "warning", b);
}

static int fsr2_create(const ups_vk_dev* d, uint32_t dw, uint32_t dh)
{
    fsr2_destroy();
    s_gpdp = (PFN_vkGetPhysicalDeviceProperties)d->gipa(d->instance, "vkGetPhysicalDeviceProperties");
    s_gpdmp = (PFN_vkGetPhysicalDeviceMemoryProperties)d->gipa(d->instance, "vkGetPhysicalDeviceMemoryProperties");
    s_gdpa = d->gdpa;
    if (!s_gpdp || !s_gpdmp || !s_gdpa) return -1;
    const size_t bytes = ffxFsr2GetScratchMemorySizeVK(d->phys);
    s_f.scratch = calloc(1, bytes);
    if (!s_f.scratch) return -1;
    FfxFsr2ContextDescription cd;
    memset(&cd, 0, sizeof cd);
    if (ffxFsr2GetInterfaceVK(&cd.callbacks, s_f.scratch, bytes, d->phys, d->gdpa) != FFX_OK) { fsr2_destroy(); return -1; }
    cd.device = ffxGetDeviceVK(d->device);
    cd.maxRenderSize.width = dw; cd.maxRenderSize.height = dh;
    cd.displaySize.width = dw; cd.displaySize.height = dh;
    /* Low-resolution vectors without the jitter, plain 0..1 depth, LDR. */
    cd.flags = FFX_FSR2_ENABLE_DYNAMIC_RESOLUTION;
    if (getenv("PS3RECOMP_TU_FSR2_CHECK")) cd.flags |= FFX_FSR2_ENABLE_DEBUG_CHECKING;
    cd.fpMessage = fsr2_message;
    const FfxErrorCode e = ffxFsr2ContextCreate(&s_f.ctx, &cd);
    if (e != FFX_OK) {
        fprintf(stderr, "[upscale] fsr2: context for %ux%u failed (%d)\n", dw, dh, (int)e);
        free(s_f.scratch); s_f.scratch = nullptr;
        return -1;
    }
    s_f.ok = 1; s_f.dw = dw; s_f.dh = dh; s_f.device = d->device;
    fprintf(stderr, "[upscale] fsr2: context for %ux%u\n", dw, dh);
    return 0;
}

static FfxResource fsr2_res(const ups_img& i, const wchar_t* name, FfxResourceStates st)
{
    return ffxGetTextureResourceVK(&s_f.ctx, i.image, i.view, i.w, i.h, i.format, name, st);
}

static int fsr2_dispatch(const ups_dispatch* p)
{
    if (!s_f.ok) return -1;
    FfxFsr2DispatchDescription dd;
    memset(&dd, 0, sizeof dd);
    dd.commandList = ffxGetCommandListVK(p->cb);
    /* GENERIC_READ is GENERAL to the backend, which is where the mod keeps them. */
    dd.color = fsr2_res(p->color, L"FSR2_InputColor", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.depth = fsr2_res(p->depth, L"FSR2_InputDepth", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.motionVectors = fsr2_res(p->motion, L"FSR2_InputMotionVectors", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.output = fsr2_res(p->output, L"FSR2_OutputUpscaledColor", FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    dd.exposure = ffxGetTextureResourceVK(&s_f.ctx, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, 1, VK_FORMAT_UNDEFINED,
                                          L"FSR2_InputExposure", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.reactive = p->reactive.image ? fsr2_res(p->reactive, L"FSR2_InputReactiveMap", FFX_RESOURCE_STATE_GENERIC_READ)
                : ffxGetTextureResourceVK(&s_f.ctx, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, 1, VK_FORMAT_UNDEFINED,
                                          L"FSR2_EmptyInputReactiveMap", FFX_RESOURCE_STATE_GENERIC_READ);
    dd.transparencyAndComposition = ffxGetTextureResourceVK(&s_f.ctx, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, 1,
                                          VK_FORMAT_UNDEFINED, L"FSR2_EmptyTransparencyAndCompositionMap",
                                          FFX_RESOURCE_STATE_GENERIC_READ);
    dd.jitterOffset.x = p->jitter_x;
    dd.jitterOffset.y = p->jitter_y;
    dd.motionVectorScale.x = p->mv_scale_x;
    dd.motionVectorScale.y = p->mv_scale_y;
    dd.renderSize.width = p->render_w;
    dd.renderSize.height = p->render_h;
    dd.enableSharpening = p->sharpness > 0.0f;
    dd.sharpness = p->sharpness;
    dd.frameTimeDelta = p->dt_ms > 0.0f && p->dt_ms < 200.0f ? p->dt_ms : 16.7f;
    dd.preExposure = 1.0f;
    dd.reset = p->reset != 0;
    dd.cameraNear = p->near_z > 0.0f ? p->near_z : 0.1f;
    dd.cameraFar = p->far_z > dd.cameraNear ? p->far_z : 10000.0f;
    dd.cameraFovAngleVertical = p->fov_y > 0.0f ? p->fov_y : 1.0f;
    dd.viewSpaceToMetersFactor = 1.0f;
    const FfxErrorCode e = ffxFsr2ContextDispatch(&s_f.ctx, &dd);
    if (e != FFX_OK) {
        static int n;
        if (n++ < 8) fprintf(stderr, "[upscale] fsr2: dispatch failed (%d)\n", (int)e);
        return -1;
    }
    return 0;
}

extern "C" const ups_backend ups_backend_fsr2 = {
    "FSR 2.2", nullptr, nullptr, fsr2_probe, fsr2_create, fsr2_dispatch, fsr2_destroy,
};
