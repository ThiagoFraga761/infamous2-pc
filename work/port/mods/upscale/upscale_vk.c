/* The upscaler mod's Vulkan side: in the present chain (rsx_vulkan_backend.c
 * vk_post_record -> rsx_upscale_hooks.vk_scale), per frame:
 *   1. the scene's depth and the frame are copied into the mod's own images
 *      (the backend's stay in GENERAL, untouched by any upscaler);
 *   2. upscale_mv.comp reprojects every pixel with the frame record's camera
 *      (upscale_mod.c) into motion vectors, and re-encodes the depth;
 *   3. the upscaler (upscale_backend.h) or the debug view (upscale_debug.comp,
 *      PS3RECOMP_VK_MV_DEBUG) writes the window rect's image, which the chain
 *      blits 1:1.
 * A frame that is not a 3D scene (a video, a menu, split screen) is left to
 * the chain as it is without the mod, and resets the history.
 *
 * Everything is recorded into the window's command buffer. Its per-frame
 * objects (uniform buffer, descriptor sets, stats) are kept per command
 * buffer, as the chain keeps its own: the next time a command buffer comes
 * round, its previous submission has completed. */
#define VK_NO_PROTOTYPES 1
#include "upscale_internal.h"
#include "upscale_backend.h"
#include "upscale_mod.h"
#include "shaders/upscale_spv.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- device functions ----------------------------------------------------- */
#define UPS_VK_FNS(X) \
    X(vkCreateImage) X(vkDestroyImage) X(vkCreateImageView) X(vkDestroyImageView) \
    X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) \
    X(vkMapMemory) X(vkUnmapMemory) X(vkCreateShaderModule) X(vkDestroyShaderModule) \
    X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) \
    X(vkDestroyPipelineLayout) X(vkCreateComputePipelines) X(vkDestroyPipeline) \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) \
    X(vkUpdateDescriptorSets) X(vkCmdPipelineBarrier) X(vkCmdCopyImage) X(vkCmdBlitImage) \
    X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdDispatch) X(vkCmdPushConstants) \
    X(vkCmdFillBuffer) X(vkDeviceWaitIdle) X(vkCreateQueryPool) X(vkDestroyQueryPool) \
    X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults)
#define UPS_DECL(n) static PFN_##n p##n;
UPS_VK_FNS(UPS_DECL)
static PFN_vkGetPhysicalDeviceMemoryProperties pvkGetPhysicalDeviceMemoryProperties;
static PFN_vkGetPhysicalDeviceFeatures pvkGetPhysicalDeviceFeatures;
static PFN_vkGetPhysicalDeviceProperties pvkGetPhysicalDeviceProperties;

typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; VkFormat fmt; uint32_t w, h; int fresh; } ups_vimg;
typedef struct { VkBuffer buf; VkDeviceMemory mem; void* ptr; VkDeviceSize size; } ups_vbuf;

#define UPS_SLOTS 3u
#define UPS_UBO_BYTES 2048u   /* upscale_mv.comp's Params: 432 floats */
typedef struct {
    VkCommandBuffer owner;
    VkDescriptorSet mv_set, dbg_set, hud_set;
    ups_vbuf ubo, stats;
    int stats_pending;
    VkQueryPool qp;               /* two timestamps around the mod's passes */
    int stamped;
} ups_slot;

static struct {
    int tried, ok;
    ups_vk_dev dev;
    VkPipelineCache pcache;
    VkPhysicalDeviceMemoryProperties memp;
    VkDescriptorSetLayout mv_dsl, dbg_dsl;
    VkPipelineLayout mv_pl, dbg_pl;
    VkShaderModule mv_sm, dbg_sm, hud_sm;
    VkPipeline mv_pipe, dbg_pipe, hud_pipe;
    VkDescriptorSetLayout hud_dsl;
    VkPipelineLayout hud_pl;
    VkDescriptorPool pool;
    ups_slot slot[UPS_SLOTS];
    ups_vimg zcopy, color[2], mv, denc, out, react;
    ups_vimg zkeep;               /* the scene's depth kept at its clear (R32F), when the frame has it */
    ups_vimg post, fin;           /* with a HUD: the frame as presented, and the result with the HUD over */
    ups_vimg* last;               /* what the last frame handed the chain */
    uint32_t cur;                 /* color[cur] is this frame's */
    int have_prev;                /* color[cur ^ 1] holds the previous frame's */
    const ups_backend* be;
    int be_ok, be_failed;
    uint32_t be_dw, be_dh;
    ups_frame fr;
    int fr_fresh;
    int reset_next;
    int last_ok;                  /* out holds the last frame's result */
    double last_ns;
    /* PS3RECOMP_VK_MV_DEBUG=2 totals, logged every 120 frames that had them */
    double s_err_mv, s_err_still, s_err_neg, s_len, s_moving, s_n;
    uint32_t s_frames;
    unsigned long frames, scaled;
} V;

static upscale_mod_caps s_caps = { .run = { -1, -1, -1, -1, -1 } };

#ifdef _WIN32
#include <windows.h>
static double ups_now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e3 / (double)f.QuadPart;
}
#else
static double ups_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}
#endif

static const ups_backend* ups_backend_for(int method)
{
    switch (method) {
    case UPS_FSR2: return &ups_backend_fsr2;
    case UPS_FSR3: return &ups_backend_fsr3;
    case UPS_FSR4: return &ups_backend_fsr4;
    case UPS_DLSS: return &ups_backend_dlss;
    case UPS_XESS: return &ups_backend_xess;
    default: return NULL;
    }
}

/* ---- before the device exists ----------------------------------------------- */
void ups_vk_instance_setup(rsx_ups_vk_inst* s)
{
    const ups_backend* b = ups_backend_for(g_ups_cfg.method);
    if (b && b->instance_setup)
        b->instance_setup(s->api_version, s->ext, s->n_ext, s->ext_cap, (PFN_vkGetInstanceProcAddr)s->get_instance_proc);
}

void ups_vk_device_setup(rsx_ups_vk_setup* s)
{
    const VkPhysicalDeviceFeatures* have = (const VkPhysicalDeviceFeatures*)s->have;
    VkPhysicalDeviceFeatures* want = (VkPhysicalDeviceFeatures*)s->want;
    /* FSR 2's and the motion pass's storage images: rg16f, r16f... and the
     * format-less output. Core features, present on every desktop GPU. */
    want->shaderStorageImageExtendedFormats = have->shaderStorageImageExtendedFormats;
    want->shaderStorageImageWriteWithoutFormat = have->shaderStorageImageWriteWithoutFormat;
    /* FSR 3.1's passes read images declared without a format. */
    want->shaderStorageImageReadWithoutFormat = have->shaderStorageImageReadWithoutFormat;
    if (!have->shaderStorageImageExtendedFormats || !have->shaderStorageImageWriteWithoutFormat)
        fprintf(stderr, "[upscale] the device lacks %s%s: no motion vectors or FSR 2\n",
                have->shaderStorageImageExtendedFormats ? "" : "shaderStorageImageExtendedFormats ",
                have->shaderStorageImageWriteWithoutFormat ? "" : "shaderStorageImageWriteWithoutFormat");
    const ups_backend* b = ups_backend_for(g_ups_cfg.method);
    if (b && b->device_setup)
        b->device_setup((VkPhysicalDevice)s->phys, (VkInstance)s->instance,
                        (PFN_vkGetInstanceProcAddr)s->get_instance_proc, s->ext, s->n_ext, s->ext_cap);
    if (b && b->device_features)
        b->device_features((VkPhysicalDevice)s->phys, (VkInstance)s->instance,
                           (PFN_vkGetInstanceProcAddr)s->get_instance_proc, have, want,
                           s->ext, s->n_ext, s->ext_cap, s->pnext);
}

/* ---- objects ---------------------------------------------------------------- */
static int ups_mem_type(uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < V.memp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (V.memp.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}

static void ups_img_free(ups_vimg* m)
{
    VkDevice d = V.dev.device;
    if (m->view) pvkDestroyImageView(d, m->view, NULL);
    if (m->img) pvkDestroyImage(d, m->img, NULL);
    if (m->mem) pvkFreeMemory(d, m->mem, NULL);
    memset(m, 0, sizeof *m);
}

/* The same image again unless its size or format changed. 1 when it was
 * (re)made, 0 when kept, -1 on failure. */
static int ups_mkimg(ups_vimg* m, VkFormat fmt, uint32_t w, uint32_t h, VkImageUsageFlags usage, VkImageAspectFlags view_aspect)
{
    if (m->img && m->fmt == fmt && m->w == w && m->h == h) return 0;
    if (m->img) { pvkDeviceWaitIdle(V.dev.device); ups_img_free(m); }
    VkImageCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt,
        .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    if (pvkCreateImage(V.dev.device, &ci, NULL, &m->img) != VK_SUCCESS) { m->img = VK_NULL_HANDLE; return -1; }
    VkMemoryRequirements mr;
    pvkGetImageMemoryRequirements(V.dev.device, m->img, &mr);
    const int t = ups_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
                                .memoryTypeIndex = (uint32_t)(t < 0 ? 0 : t) };
    if (t < 0 || pvkAllocateMemory(V.dev.device, &ai, NULL, &m->mem) != VK_SUCCESS ||
        pvkBindImageMemory(V.dev.device, m->img, m->mem, 0) != VK_SUCCESS) { ups_img_free(m); return -1; }
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = m->img,
                                 .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                 .subresourceRange = { view_aspect, 0, 1, 0, 1 } };
    if (pvkCreateImageView(V.dev.device, &vi, NULL, &m->view) != VK_SUCCESS) { m->view = VK_NULL_HANDLE; ups_img_free(m); return -1; }
    m->fmt = fmt; m->w = w; m->h = h; m->fresh = 1;
    return 1;
}

static int ups_buf(ups_vbuf* b, VkDeviceSize size, VkBufferUsageFlags usage)
{
    VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage,
                              .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    if (pvkCreateBuffer(V.dev.device, &ci, NULL, &b->buf) != VK_SUCCESS) return -1;
    VkMemoryRequirements mr;
    pvkGetBufferMemoryRequirements(V.dev.device, b->buf, &mr);
    const int t = ups_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
                                .memoryTypeIndex = (uint32_t)(t < 0 ? 0 : t) };
    if (t < 0 || pvkAllocateMemory(V.dev.device, &ai, NULL, &b->mem) != VK_SUCCESS ||
        pvkBindBufferMemory(V.dev.device, b->buf, b->mem, 0) != VK_SUCCESS ||
        pvkMapMemory(V.dev.device, b->mem, 0, size, 0, &b->ptr) != VK_SUCCESS) return -1;
    b->size = size;
    return 0;
}

static void ups_buf_free(ups_vbuf* b)
{
    if (b->buf) pvkDestroyBuffer(V.dev.device, b->buf, NULL);
    if (b->mem) pvkFreeMemory(V.dev.device, b->mem, NULL);   /* unmaps */
    memset(b, 0, sizeof *b);
}

static int ups_pipeline(const uint32_t* code, size_t bytes, VkDescriptorSetLayout dsl, uint32_t push,
                        VkShaderModule* sm, VkPipelineLayout* pl, VkPipeline* pipe)
{
    VkShaderModuleCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code };
    if (pvkCreateShaderModule(V.dev.device, &si, NULL, sm) != VK_SUCCESS) return -1;
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, push };
    VkPipelineLayoutCreateInfo li = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                      .pSetLayouts = &dsl, .pushConstantRangeCount = push ? 1u : 0u,
                                      .pPushConstantRanges = push ? &pr : NULL };
    if (pvkCreatePipelineLayout(V.dev.device, &li, NULL, pl) != VK_SUCCESS) return -1;
    VkComputePipelineCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                   .module = *sm, .pName = "main" },
        .layout = *pl };
    return pvkCreateComputePipelines(V.dev.device, V.pcache, 1, &ci, NULL, pipe) == VK_SUCCESS ? 0 : -1;
}

static int ups_dsl(const VkDescriptorType* types, uint32_t n, VkDescriptorSetLayout* out)
{
    VkDescriptorSetLayoutBinding b[8];
    for (uint32_t i = 0; i < n; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .bindingCount = n, .pBindings = b };
    return pvkCreateDescriptorSetLayout(V.dev.device, &ci, NULL, out) == VK_SUCCESS ? 0 : -1;
}

static void ups_vk_teardown(void)
{
    if (!V.dev.device) return;
    if (V.be && V.be_ok) V.be->destroy();
    V.be_ok = 0;
    for (uint32_t i = 0; i < UPS_SLOTS; i++) {
        if (V.slot[i].qp) pvkDestroyQueryPool(V.dev.device, V.slot[i].qp, NULL);
        ups_buf_free(&V.slot[i].ubo); ups_buf_free(&V.slot[i].stats);
    }
    ups_img_free(&V.zcopy); ups_img_free(&V.zkeep); ups_img_free(&V.color[0]); ups_img_free(&V.color[1]);
    ups_img_free(&V.mv); ups_img_free(&V.denc); ups_img_free(&V.out); ups_img_free(&V.react);
    ups_img_free(&V.post); ups_img_free(&V.fin);
    VkDevice d = V.dev.device;
    if (V.mv_pipe) pvkDestroyPipeline(d, V.mv_pipe, NULL);
    if (V.dbg_pipe) pvkDestroyPipeline(d, V.dbg_pipe, NULL);
    if (V.hud_pipe) pvkDestroyPipeline(d, V.hud_pipe, NULL);
    if (V.hud_pl) pvkDestroyPipelineLayout(d, V.hud_pl, NULL);
    if (V.hud_sm) pvkDestroyShaderModule(d, V.hud_sm, NULL);
    if (V.hud_dsl) pvkDestroyDescriptorSetLayout(d, V.hud_dsl, NULL);
    if (V.mv_pl) pvkDestroyPipelineLayout(d, V.mv_pl, NULL);
    if (V.dbg_pl) pvkDestroyPipelineLayout(d, V.dbg_pl, NULL);
    if (V.mv_sm) pvkDestroyShaderModule(d, V.mv_sm, NULL);
    if (V.dbg_sm) pvkDestroyShaderModule(d, V.dbg_sm, NULL);
    if (V.mv_dsl) pvkDestroyDescriptorSetLayout(d, V.mv_dsl, NULL);
    if (V.dbg_dsl) pvkDestroyDescriptorSetLayout(d, V.dbg_dsl, NULL);
    if (V.pool) pvkDestroyDescriptorPool(d, V.pool, NULL);
    memset(&V, 0, sizeof V);
    V.tried = 1;   /* not again in this process */
}

static int ups_vk_init(const rsx_ups_vk_ctx* c)
{
    if (V.tried) return V.ok ? 0 : -1;
    V.tried = 1;
    V.dev.instance = (VkInstance)c->instance;
    V.dev.phys = (VkPhysicalDevice)c->phys;
    V.dev.device = (VkDevice)c->device;
    V.dev.queue_family = c->queue_family;
    V.dev.gipa = (PFN_vkGetInstanceProcAddr)c->get_instance_proc;
    V.dev.gdpa = (PFN_vkGetDeviceProcAddr)c->get_device_proc;
    V.pcache = (VkPipelineCache)c->pipeline_cache;
#define UPS_LOAD(n) if (!(p##n = (PFN_##n)V.dev.gdpa(V.dev.device, #n))) { fprintf(stderr, "[upscale] no %s\n", #n); return -1; }
    UPS_VK_FNS(UPS_LOAD)
    pvkGetPhysicalDeviceMemoryProperties = (PFN_vkGetPhysicalDeviceMemoryProperties)V.dev.gipa(V.dev.instance, "vkGetPhysicalDeviceMemoryProperties");
    pvkGetPhysicalDeviceFeatures = (PFN_vkGetPhysicalDeviceFeatures)V.dev.gipa(V.dev.instance, "vkGetPhysicalDeviceFeatures");
    pvkGetPhysicalDeviceProperties = (PFN_vkGetPhysicalDeviceProperties)V.dev.gipa(V.dev.instance, "vkGetPhysicalDeviceProperties");
    if (!pvkGetPhysicalDeviceMemoryProperties || !pvkGetPhysicalDeviceFeatures || !pvkGetPhysicalDeviceProperties) return -1;
    pvkGetPhysicalDeviceMemoryProperties(V.dev.phys, &V.memp);
    VkPhysicalDeviceFeatures f;
    pvkGetPhysicalDeviceFeatures(V.dev.phys, &f);
    if (!f.shaderStorageImageExtendedFormats || !f.shaderStorageImageWriteWithoutFormat) {
        fprintf(stderr, "[upscale] off: the device lacks the storage-image formats the passes write\n");
        return -1;
    }
    const VkDescriptorType mv_t[6] = { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                       VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE };
    const VkDescriptorType dbg_t[6] = { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER };
    const VkDescriptorType hud_t[4] = { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE };
    if (ups_dsl(mv_t, 6, &V.mv_dsl) || ups_dsl(dbg_t, 6, &V.dbg_dsl) || ups_dsl(hud_t, 4, &V.hud_dsl) ||
        ups_pipeline(ups_hud_spv, sizeof ups_hud_spv, V.hud_dsl, 32, &V.hud_sm, &V.hud_pl, &V.hud_pipe) ||
        ups_pipeline(ups_mv_spv, sizeof ups_mv_spv, V.mv_dsl, 0, &V.mv_sm, &V.mv_pl, &V.mv_pipe) ||
        ups_pipeline(ups_debug_spv, sizeof ups_debug_spv, V.dbg_dsl, 32, &V.dbg_sm, &V.dbg_pl, &V.dbg_pipe)) {
        fprintf(stderr, "[upscale] off: the motion-vector pipelines could not be made\n");
        return -1;
    }
    const VkDescriptorPoolSize ps[4] = {
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 10u * UPS_SLOTS }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 6u * UPS_SLOTS },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, UPS_SLOTS }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, UPS_SLOTS } };
    VkDescriptorPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                       .maxSets = 3u * UPS_SLOTS, .poolSizeCount = 4, .pPoolSizes = ps };
    if (pvkCreateDescriptorPool(V.dev.device, &pci, NULL, &V.pool) != VK_SUCCESS) return -1;
    for (uint32_t i = 0; i < UPS_SLOTS; i++) {
        const VkDescriptorSetLayout l[3] = { V.mv_dsl, V.dbg_dsl, V.hud_dsl };
        VkDescriptorSet s[3];
        VkDescriptorSetAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                           .descriptorPool = V.pool, .descriptorSetCount = 3, .pSetLayouts = l };
        VkQueryPoolCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                     .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 };
        if (pvkCreateQueryPool(V.dev.device, &qi, NULL, &V.slot[i].qp) != VK_SUCCESS) V.slot[i].qp = VK_NULL_HANDLE;
        if (pvkAllocateDescriptorSets(V.dev.device, &ai, s) != VK_SUCCESS ||
            ups_buf(&V.slot[i].ubo, UPS_UBO_BYTES, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) ||
            ups_buf(&V.slot[i].stats, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT))
            return -1;
        V.slot[i].mv_set = s[0]; V.slot[i].dbg_set = s[1]; V.slot[i].hud_set = s[2];
    }
    /* The upscaler: which one, and whether it can run here. */
    V.be = ups_backend_for(g_ups_cfg.method);
    for (int m = UPS_FSR2; m < UPS_N_METHODS; m++) {
        const ups_backend* b = ups_backend_for(m);
        char why[96] = "";
        const int ok = b && b->probe && b->probe(&V.dev, why);
        s_caps.run[m - 1] = ok;
        snprintf(s_caps.why[m - 1], sizeof s_caps.why[m - 1], "%s", ok ? "" : why);
        if (b && b == V.be && !ok) {
            /* The best one that runs: FSR 3.1, else FSR 2.2 (both built in). */
            const ups_backend* fb = ups_backend_fsr3.probe(&V.dev, why) ? &ups_backend_fsr3 : &ups_backend_fsr2;
            fprintf(stderr, "[upscale] %s cannot run here (%s): %s instead\n", b->name,
                    s_caps.why[m - 1][0] ? s_caps.why[m - 1] : "unavailable", fb->name);
            V.be = fb;
        }
    }
    V.ok = 1;
    fprintf(stderr, "[upscale] Vulkan side ready: %s%s\n", V.be ? V.be->name : "no upscaler",
            g_ups_cfg.debug ? ", debug view" : "");
    return 0;
}

/* ---- per frame ---------------------------------------------------------------- */
void ups_vk_frame(void)
{
    /* The last frame was taken but the present chain never asked for the upscaler (the window turned
     * smaller than the picture, say): its draws were jittered for nothing and the next ones must not
     * be, or the image shakes with nothing to resolve it. The next scaled frame sets the size again. */
    if (V.fr_fresh && !V.fr.repeat) ups_set_render_size(0, 0, 0, 0);
    V.fr_fresh = ups_frame_pop(&V.fr);
}

void ups_vk_shutdown(void* device)
{
    if (V.dev.device && V.dev.device == (VkDevice)device) ups_vk_teardown();
}

static void ups_barrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkAccessFlags sa,
                        VkPipelineStageFlags dst, VkAccessFlags da)
{
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = sa, .dstAccessMask = da };
    pvkCmdPipelineBarrier(cb, src, dst, 0, 1, &mb, 0, NULL, 0, NULL);
}

static VkImageMemoryBarrier ups_to_general(const ups_vimg* m, VkImageAspectFlags aspect, int discard)
{
    return (VkImageMemoryBarrier){
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                         VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        /* FSR 2 leaves the images it read in SHADER_READ_ONLY_OPTIMAL; the
         * ones rewritten every frame start over from UNDEFINED. */
        .oldLayout = discard || m->fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = m->img, .subresourceRange = { aspect, 0, 1, 0, 1 } };
}

/* What the slot's last use left in its stats buffer (that use has completed). */
/* PS3RECOMP_VK_GPUPROF=1: the mod's GPU time, averaged over 300 frames. */
static double s_gpu_ms; static uint32_t s_gpu_n; static float s_ts_period; static int s_gpuprof = -1;
static void ups_collect_time(ups_slot* sl)
{
    if (!sl->stamped || !sl->qp) return;
    sl->stamped = 0;
    uint64_t ts[2];
    if (pvkGetQueryPoolResults(V.dev.device, sl->qp, 0, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) != VK_SUCCESS ||
        ts[1] < ts[0]) return;
    s_gpu_ms += (double)(ts[1] - ts[0]) * s_ts_period / 1e6;
    if (++s_gpu_n == 300u) {
        fprintf(stderr, "[vk-gpuprof] upscaler mod (%s): %.3f ms/frame\n",
                g_ups_cfg.debug >= UPS_DBG_MV && g_ups_cfg.debug <= UPS_DBG_DEPTH ? "debug view" : V.be ? V.be->name : "?",
                s_gpu_ms / 300.0);
        s_gpu_ms = 0.0; s_gpu_n = 0;
    }
}

static void ups_collect(ups_slot* sl)
{
    ups_collect_time(sl);
    if (!sl->stats_pending) return;
    sl->stats_pending = 0;
    const uint32_t* s = (const uint32_t*)sl->stats.ptr;
    if (!s[2]) return;
    V.s_err_mv += s[0] / 255.0; V.s_err_still += s[1] / 255.0;
    V.s_len += s[3] / 16.0; V.s_moving += s[4]; V.s_n += s[2]; V.s_err_neg += s[5] / 255.0;
    if (++V.s_frames == 120u) {
        fprintf(stderr, "[upscale] mv debug, 120 frames: luma error through the vectors %.4f, without them %.4f "
                "(%.1f%% less), through the vectors reversed %.4f; mean vector %.2f px, %.1f%% of pixels moving\n",
                V.s_err_mv / V.s_n, V.s_err_still / V.s_n,
                V.s_err_still > 0.0 ? 100.0 * (1.0 - V.s_err_mv / V.s_err_still) : 0.0,
                V.s_err_neg / V.s_n, V.s_len / V.s_n, 100.0 * V.s_moving / V.s_n);
        V.s_err_mv = V.s_err_still = V.s_err_neg = V.s_len = V.s_moving = V.s_n = 0.0;
        V.s_frames = 0;
    }
}

/* src (GENERAL) into dst at the same size: a copy, or a blit for another format. */
static void ups_copy_color(VkCommandBuffer cb, VkImage src, VkFormat fmt, const ups_vimg* dst, uint32_t w, uint32_t h)
{
    if (fmt == dst->fmt) {
        const VkImageCopy cc = { .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                                 .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .extent = { w, h, 1 } };
        pvkCmdCopyImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, dst->img, VK_IMAGE_LAYOUT_GENERAL, 1, &cc);
    } else {
        const VkImageBlit bl = { .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                                 .srcOffsets = { { 0, 0, 0 }, { (int32_t)w, (int32_t)h, 1 } },
                                 .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                                 .dstOffsets = { { 0, 0, 0 }, { (int32_t)w, (int32_t)h, 1 } } };
        pvkCmdBlitImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, dst->img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_NEAREST);
    }
}

static int ups_vk_scale_frame(const rsx_ups_vk_ctx* c, rsx_ups_vk_out* out)
{
    if (c->sync) return 0;
    if (!V.fr_fresh) return 0;
    V.fr_fresh = 0;
    const ups_frame* f = &V.fr;
    V.frames++;
    if (f->repeat) {
        /* The same frame again: the last result, if the last frame had one. */
        if (!V.last_ok || !V.last || !V.last->img || V.last->w != c->dw || V.last->h != c->dh) return 0;
        out->image = V.last->img; out->view = V.last->view; out->w = c->dw; out->h = c->dh;
        return 1;
    }
    V.last_ok = 0;
    if (!f->scene || f->split || !f->zeta) { V.reset_next = 1; V.have_prev = 0; return 0; }
    if (g_ups_cfg.method == UPS_NONE && !g_ups_cfg.debug) return 0;
    if (ups_vk_init(c)) return 0;

    rsx_ups_vk_depth zd;
    if (c->depth(f->zeta, &zd) || !zd.mgw || !zd.mgh) { V.reset_next = 1; return 0; }
    const uint32_t sw = c->sw, sh = c->sh, dw = c->dw, dh = c->dh;
    const VkImageUsageFlags rw_use = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    int remade = 0, r;
    if ((r = ups_mkimg(&V.zcopy, (VkFormat)zd.format, zd.w, zd.h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                     VK_IMAGE_ASPECT_DEPTH_BIT)) < 0) goto fail;
    remade |= r;
    for (int i = 0; i < 2; i++) {
        if ((r = ups_mkimg(&V.color[i], VK_FORMAT_R8G8B8A8_UNORM, sw, sh, rw_use, VK_IMAGE_ASPECT_COLOR_BIT)) < 0) goto fail;
        remade |= r;
    }
    if ((r = ups_mkimg(&V.mv, VK_FORMAT_R16G16_SFLOAT, sw, sh, rw_use, VK_IMAGE_ASPECT_COLOR_BIT)) < 0) goto fail;
    remade |= r;
    if ((r = ups_mkimg(&V.denc, VK_FORMAT_R32_SFLOAT, sw, sh, rw_use, VK_IMAGE_ASPECT_COLOR_BIT)) < 0) goto fail;
    remade |= r;
    if ((r = ups_mkimg(&V.react, VK_FORMAT_R8_UNORM, sw, sh, rw_use, VK_IMAGE_ASPECT_COLOR_BIT)) < 0) goto fail;
    remade |= r;
    if ((r = ups_mkimg(&V.out, VK_FORMAT_R8G8B8A8_UNORM, dw, dh, rw_use, VK_IMAGE_ASPECT_COLOR_BIT)) < 0) goto fail;
    remade |= r;
    /* The HUD's snapshot (upscale_mod.c ups_hud_start): the upscaler takes
     * it, the frame as presented goes over the result where they differ. */
    rsx_ups_vk_tex hud = { 0 };
    const int has_hud = f->hud_snap && c->texture && !c->texture(f->hud_snap, &hud) && hud.w == sw && hud.h == sh;
    if (has_hud && g_ups_cfg.log) {
        static int said;
        if (!said++) fprintf(stderr, "[upscale] HUD snapshot %ux%u format %u, frame %ux%u format %u (guest %ux%u)\n",
                             hud.w, hud.h, hud.format, sw, sh, c->src_format, c->gw, c->gh);
    }
    if (has_hud) {
        if (ups_mkimg(&V.post, VK_FORMAT_R8G8B8A8_UNORM, sw, sh, rw_use, VK_IMAGE_ASPECT_COLOR_BIT) < 0 ||
            ups_mkimg(&V.fin, VK_FORMAT_R8G8B8A8_UNORM, dw, dh, rw_use, VK_IMAGE_ASPECT_COLOR_BIT) < 0) goto fail;
    }
    /* The scene's depth as it was before the game cleared it for the HUD. */
    rsx_ups_vk_tex zk = { 0 };
    const int has_zk = f->zkept && c->texture && !c->texture(f->zkept, &zk) && zk.w == zd.w && zk.h == zd.h &&
                       zk.format == (uint32_t)VK_FORMAT_R32_SFLOAT &&
                       ups_mkimg(&V.zkeep, VK_FORMAT_R32_SFLOAT, zd.w, zd.h,
                                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT) >= 0;
    if (remade) { V.reset_next = 1; V.have_prev = 0; }

    /* The upscaler for this rect. */
    /* Views 1-3 replace the picture; 4 (the HUD mask) goes over the upscaler's. */
    const int dbg_view = g_ups_cfg.debug >= UPS_DBG_MV && g_ups_cfg.debug <= UPS_DBG_DEPTH;
    const int use_be = !dbg_view && V.be && !V.be_failed;
    if (use_be && (!V.be_ok || V.be_dw != dw || V.be_dh != dh)) {
        if (V.be_ok) { pvkDeviceWaitIdle(V.dev.device); V.be->destroy(); V.be_ok = 0; }
        if (V.be->create(&V.dev, dw, dh)) {
            V.be_failed = 1;
            fprintf(stderr, "[upscale] %s could not start: the chain keeps its own scaling\n", V.be->name);
        } else {
            V.be_ok = 1; V.be_dw = dw; V.be_dh = dh; V.reset_next = 1;
        }
    }
    if (!dbg_view && !V.be_ok) return 0;

    ups_slot* sl = NULL;
    for (uint32_t i = 0; i < UPS_SLOTS && !sl; i++)
        if (V.slot[i].owner == (VkCommandBuffer)c->cb || !V.slot[i].owner) { V.slot[i].owner = (VkCommandBuffer)c->cb; sl = &V.slot[i]; }
    if (!sl) return 0;
    ups_collect(sl);

    VkCommandBuffer cb = (VkCommandBuffer)c->cb;
    V.cur ^= 1u;
    ups_vimg* col = &V.color[V.cur];
    ups_vimg* prev = &V.color[V.cur ^ 1u];

    /* Everything submitted before (the frame, the last frame's reads of these). */
    VkImageMemoryBarrier ib[12];
    uint32_t nib = 0;
    ib[nib++] = ups_to_general(&V.zcopy, (VkImageAspectFlags)zd.aspect, 1);
    ib[nib++] = ups_to_general(col, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    ib[nib++] = ups_to_general(&V.mv, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    ib[nib++] = ups_to_general(&V.denc, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    ib[nib++] = ups_to_general(&V.react, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    ib[nib++] = ups_to_general(&V.out, VK_IMAGE_ASPECT_COLOR_BIT, 0);
    if (prev->fresh) ib[nib++] = ups_to_general(prev, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    if (has_zk) { ib[nib++] = ups_to_general(&V.zkeep, VK_IMAGE_ASPECT_COLOR_BIT, 1); V.zkeep.fresh = 0; }
    if (has_hud) {
        ib[nib++] = ups_to_general(&V.post, VK_IMAGE_ASPECT_COLOR_BIT, 1);
        ib[nib++] = ups_to_general(&V.fin, VK_IMAGE_ASPECT_COLOR_BIT, 1);
        V.post.fresh = V.fin.fresh = 0;
    }
    V.zcopy.fresh = col->fresh = V.mv.fresh = V.denc.fresh = V.out.fresh = prev->fresh = V.react.fresh = 0;
    if (s_gpuprof < 0) {
        const char* e = getenv("PS3RECOMP_VK_GPUPROF");
        s_gpuprof = e && e[0] == '1';
        VkPhysicalDeviceProperties pp;
        pvkGetPhysicalDeviceProperties(V.dev.phys, &pp);
        s_ts_period = pp.limits.timestampPeriod;
    }
    const int timed = s_gpuprof && sl->qp && s_ts_period > 0.0f;
    if (timed) {
        pvkCmdResetQueryPool(cb, sl->qp, 0, 2);
        pvkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, sl->qp, 0);
    }
    pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          0, 0, NULL, 0, NULL, nib, ib);
    ups_barrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);

    /* 1. The depth and the frame into the mod's images. */
    const VkImageCopy zc = { .srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 },
                             .dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 },
                             .extent = { zd.w, zd.h, 1 } };
    pvkCmdCopyImage(cb, (VkImage)zd.image, VK_IMAGE_LAYOUT_GENERAL, V.zcopy.img, VK_IMAGE_LAYOUT_GENERAL, 1, &zc);
    if (has_zk) ups_copy_color(cb, (VkImage)zk.image, VK_FORMAT_R32_SFLOAT, &V.zkeep, zd.w, zd.h);
    if (has_hud) {
        ups_copy_color(cb, (VkImage)hud.image, (VkFormat)hud.format, col, sw, sh);
        ups_copy_color(cb, (VkImage)c->src_image, (VkFormat)c->src_format, &V.post, sw, sh);
    } else {
        ups_copy_color(cb, (VkImage)c->src_image, (VkFormat)c->src_format, col, sw, sh);
    }
    ups_barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

    /* 2. Motion vectors and depth. */
    {
        float* u = (float*)sl->ubo.ptr;
        memset(u, 0, UPS_UBO_BYTES);
        for (int i = 0; i < 16; i++) u[i] = f->has_cam ? f->reproj[i] : (i % 5 == 0 ? 1.0f : 0.0f);
        const float jnx = 2.0f * f->jx / (float)sw, jny = 2.0f * f->jy / (float)sh;
        u[16] = f->xf[0] != 0.0f ? f->xf[0] : 1.0f; u[17] = f->xf[1] != 0.0f ? f->xf[1] : 1.0f;
        u[18] = f->xf[2] != 0.0f ? f->xf[2] : 1.0f;
        u[20] = f->xf[4] + jnx; u[21] = f->xf[5] + jny; u[22] = f->xf[6];
        u[24] = f->xf[4]; u[25] = f->xf[5]; u[26] = f->xf[6];
        u[28] = f->z_a; u[29] = f->z_b; u[30] = f->z_s; u[31] = f->has_cam ? 1.0f : 0.0f;
        u[32] = f->near_z; u[33] = f->far_z;
        int32_t* s = (int32_t*)(u + 36);
        s[0] = (int32_t)sw; s[1] = (int32_t)sh; s[2] = (int32_t)zd.w; s[3] = (int32_t)zd.h;
        const uint32_t fgw = c->gw ? c->gw : sw, fgh = c->gh ? c->gh : sh;
        u[40] = (float)fgw / (float)sw * (float)zd.mw / (float)zd.mgw;
        u[41] = (float)fgh / (float)sh * (float)zd.mh / (float)zd.mgh;
        static int hud_depth = -1;   /* PS3RECOMP_TU_HUD_DEPTH=0: the HUD's pixels move with the scene (A/B) */
        if (hud_depth < 0) { const char* e = getenv("PS3RECOMP_TU_HUD_DEPTH"); hud_depth = !(e && e[0] == '0'); }
        /* With the scene's depth kept at its clear, what is in the buffer at
         * the present is the HUD's: zero motion there. */
        u[42] = has_zk && hud_depth ? 1.0f : 0.0f; u[43] = 1.0f;
        /* std140: nobj at 44, then 16 rects, 16 depth ranges, 16 matrices. */
        ((int32_t*)u)[44] = f->has_cam ? (int32_t)f->n_obj : 0;
        for (uint32_t k = 0; k < f->n_obj && k < UPS_MAX_OBJ; k++) {
            memcpy(u + 48 + k * 4, f->obj[k].rect, 16);
            u[48 + 64 + k * 4] = f->obj[k].z[0]; u[48 + 64 + k * 4 + 1] = f->obj[k].z[1];
            memcpy(u + 48 + 128 + k * 16, f->obj[k].m, 64);
        }
        VkDescriptorImageInfo ii[6] = {
            { VK_NULL_HANDLE, has_zk ? V.zkeep.view : V.zcopy.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.mv.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.denc.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.zcopy.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.react.view, VK_IMAGE_LAYOUT_GENERAL } };
        VkDescriptorBufferInfo bi = { sl->ubo.buf, 0, UPS_UBO_BYTES };
        VkWriteDescriptorSet w[6];
        for (uint32_t i = 0; i < 6; i++)
            w[i] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sl->mv_set,
                                           .dstBinding = i, .descriptorCount = 1,
                                           .descriptorType = i == 0 || i == 4 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                                           : i < 3 || i == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                   : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                           .pImageInfo = i != 3 ? &ii[i] : NULL, .pBufferInfo = i == 3 ? &bi : NULL };
        pvkUpdateDescriptorSets(V.dev.device, 6, w, 0, NULL);
        pvkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, V.mv_pipe);
        pvkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, V.mv_pl, 0, 1, &sl->mv_set, 0, NULL);
        pvkCmdDispatch(cb, (sw + 7u) / 8u, (sh + 7u) / 8u, 1);
        ups_barrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    }

    /* 3. The window rect. */
    const double now = ups_now_ms();
    const float dt = V.last_ns > 0.0 ? (float)(now - V.last_ns) : 16.7f;
    V.last_ns = now;
    const int reset = V.reset_next || f->reset || !f->has_cam;
    V.reset_next = 0;
    if (dbg_view) {
        /* PS3RECOMP_TU_DEBUG_RAWZ=1: view 3 shows the game's depth as drawn, not as handed on. */
        static int dbg_raw_z = -1;
        if (dbg_raw_z < 0) { const char* e = getenv("PS3RECOMP_TU_DEBUG_RAWZ"); dbg_raw_z = e && e[0] == '1'; }
        const int stats = g_ups_cfg.debug == UPS_DBG_ERROR && V.have_prev && !reset;
        if (stats) {
            pvkCmdFillBuffer(cb, sl->stats.buf, 0, 64, 0);
            ups_barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        }
        VkDescriptorImageInfo ii[5] = {
            { VK_NULL_HANDLE, col->view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.have_prev ? prev->view : col->view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.mv.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, dbg_raw_z ? (has_zk ? V.zkeep.view : V.zcopy.view) : V.denc.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.out.view, VK_IMAGE_LAYOUT_GENERAL } };
        VkDescriptorBufferInfo bi = { sl->stats.buf, 0, 64 };
        VkWriteDescriptorSet w[6];
        for (uint32_t i = 0; i < 6; i++)
            w[i] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sl->dbg_set,
                                           .dstBinding = i, .descriptorCount = 1,
                                           .descriptorType = i < 4 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                                           : i == 4 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                    : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                           .pImageInfo = i < 5 ? &ii[i] : NULL, .pBufferInfo = i == 5 ? &bi : NULL };
        pvkUpdateDescriptorSets(V.dev.device, 6, w, 0, NULL);
        const int32_t pc[8] = { (int32_t)sw, (int32_t)sh, g_ups_cfg.debug, stats, (int32_t)dw, (int32_t)dh, 0, 0 };
        pvkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, V.dbg_pipe);
        pvkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, V.dbg_pl, 0, 1, &sl->dbg_set, 0, NULL);
        pvkCmdPushConstants(cb, V.dbg_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        pvkCmdDispatch(cb, (dw + 7u) / 8u, (dh + 7u) / 8u, 1);
        if (stats) {
            ups_barrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                        VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
            sl->stats_pending = 1;
        }
    } else {
        /* PS3RECOMP_TU_REACTIVE=0: no reactive mask (A/B). */
        static int use_react = -1;
        if (use_react < 0) { const char* e = getenv("PS3RECOMP_TU_REACTIVE"); use_react = !(e && e[0] == '0'); }
        const ups_dispatch d = {
            .cb = cb,
            .color = { col->img, col->view, col->fmt, col->w, col->h },
            .depth = { V.denc.img, V.denc.view, V.denc.fmt, V.denc.w, V.denc.h },
            .motion = { V.mv.img, V.mv.view, V.mv.fmt, V.mv.w, V.mv.h },
            .reactive = { use_react ? V.react.img : VK_NULL_HANDLE, V.react.view, V.react.fmt, V.react.w, V.react.h },
            .output = { V.out.img, V.out.view, V.out.fmt, V.out.w, V.out.h },
            .render_w = sw, .render_h = sh,
            .jitter_x = f->jx, .jitter_y = f->jy * g_ups_cfg.jitter_sign,
            .mv_scale_x = (float)sw, .mv_scale_y = (float)sh,
            .near_z = f->near_z, .far_z = f->far_z, .fov_y = f->fov_y,
            .sharpness = g_ups_cfg.sharpness, .dt_ms = dt, .reset = reset };
        if (V.be->dispatch(&d)) {
            V.reset_next = 1;
            return 0;
        }
    }
    ups_vimg* res = &V.out;
    if (has_hud && !dbg_view) {
        ups_barrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        /* Every upscaler leaves its inputs in SHADER_READ_ONLY_OPTIMAL
         * (upscale_backend.h): the pre copy back to GENERAL for this pass. */
        VkImageMemoryBarrier pb = ups_to_general(col, VK_IMAGE_ASPECT_COLOR_BIT, 0);
        pb.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              0, 0, NULL, 0, NULL, 1, &pb);
        VkDescriptorImageInfo ii[4] = {
            { VK_NULL_HANDLE, col->view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.post.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.out.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, V.fin.view, VK_IMAGE_LAYOUT_GENERAL } };
        VkWriteDescriptorSet w[4];
        for (uint32_t i = 0; i < 4; i++)
            w[i] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sl->hud_set,
                                           .dstBinding = i, .descriptorCount = 1,
                                           .descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                           .pImageInfo = &ii[i] };
        pvkUpdateDescriptorSets(V.dev.device, 4, w, 0, NULL);
        static int hud_diff = -1;   /* PS3RECOMP_TU_DEBUG_HUDDIFF=1: view 4 shows |presented - snapshot| x8 */
        if (hud_diff < 0) { const char* e = getenv("PS3RECOMP_TU_DEBUG_HUDDIFF"); hud_diff = e && e[0] >= '1' && e[0] <= '2' ? e[0] - '0' : 0; }
        const int32_t pc[8] = { (int32_t)sw, (int32_t)sh, g_ups_cfg.debug == UPS_DBG_HUD ? 1 + hud_diff : 0, 0,
                                (int32_t)dw, (int32_t)dh, 0, 0 };
        pvkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, V.hud_pipe);
        pvkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, V.hud_pl, 0, 1, &sl->hud_set, 0, NULL);
        pvkCmdPushConstants(cb, V.hud_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        pvkCmdDispatch(cb, (dw + 7u) / 8u, (dh + 7u) / 8u, 1);
        res = &V.fin;
    }
    /* The chain blits out of it next. */
    VkImageMemoryBarrier ob = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = res->img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          0, 0, NULL, 0, NULL, 1, &ob);
    if (timed) {
        pvkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, sl->qp, 1);
        sl->stamped = 1;
    }
    V.have_prev = 1;
    V.last_ok = 1;
    V.last = res;
    ups_set_render_size(sw, sh, dw, dh);
    if (!V.scaled++ || g_ups_cfg.log)
        if (V.scaled == 1 || V.scaled % 600u == 0)
            fprintf(stderr, "[upscale] %s %ux%u -> %ux%u (frame %lu, jitter %.3f %.3f, camera %s, HUD %s)\n",
                    dbg_view ? "debug view" : V.be->name, sw, sh, dw, dh,
                    V.frames, f->jx, f->jy, f->has_cam ? "known" : "unknown", has_hud ? "laid over" : "in the picture");
    out->image = res->img; out->view = res->view; out->w = dw; out->h = dh;
    return 1;
fail:
    fprintf(stderr, "[upscale] no memory for the pass's images: off\n");
    ups_vk_teardown();
    return 0;
}

/* A frame that does not go through the upscaler must not be jittered either:
 * the drain jitters only while the size it is told is not 0. */
int ups_vk_scale(const rsx_ups_vk_ctx* c, rsx_ups_vk_out* out)
{
    const int fresh = V.fr_fresh && !c->sync;
    const int repeat = fresh && V.fr.repeat;
    const int r = ups_vk_scale_frame(c, out);
    if (fresh && !repeat && !r) ups_set_render_size(0, 0, 0, 0);
    return r;
}

void upscale_mod_get_caps(upscale_mod_caps* out)
{
    *out = s_caps;
    out->built[UPSCALE_M_FSR2] = out->built[UPSCALE_M_FSR3] = out->built[UPSCALE_M_FSR4] = 1;
#ifdef UPS_HAVE_DLSS
    out->built[UPSCALE_M_DLSS] = 1;
#endif
#ifdef UPS_HAVE_XESS
    out->built[UPSCALE_M_XESS] = 1;
#endif
}
