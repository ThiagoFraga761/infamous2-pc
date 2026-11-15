/* Offline test of the upscaler mod's motion vectors: the real upscale_mv.comp
 * (shaders/upscale_spv.h) on the GPU, fed by the real camera arithmetic
 * (upscale_math.h), against vectors worked out analytically. No game.
 *
 * A synthetic camera pair as the game's CView stores it (three axis rows and
 * the eye at +0x70, a GL-style perspective at +0xF0, row-vector layout as
 * well as column-vector), a depth buffer of a bumpy surface drawn with
 * jitter, and the inFAMOUS viewport transform (xf of rsx_draw_engine.c). For
 * every pixel the surface point is projected into the previous camera; the
 * shader's vector has to match that to well under a pixel, and its depth
 * the D3D encoding FSR 2 is told about.
 *
 *   sh run_mv_test.sh            (builds and runs; exit 0 on pass)
 */
#define VK_NO_PROTOTYPES 1
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../upscale_math.h"
#include "../shaders/upscale_spv.h"

#define W 320u
#define H 180u

static PFN_vkGetInstanceProcAddr gipa;
#define G(n) static PFN_##n p##n;
G(vkCreateInstance) G(vkEnumeratePhysicalDevices) G(vkGetPhysicalDeviceQueueFamilyProperties)
G(vkGetPhysicalDeviceMemoryProperties) G(vkGetPhysicalDeviceFeatures) G(vkGetPhysicalDeviceProperties)
G(vkCreateDevice) G(vkGetDeviceProcAddr) G(vkGetDeviceQueue) G(vkCreateCommandPool) G(vkAllocateCommandBuffers)
G(vkBeginCommandBuffer) G(vkEndCommandBuffer) G(vkQueueSubmit) G(vkQueueWaitIdle) G(vkCreateImage)
G(vkGetImageMemoryRequirements) G(vkAllocateMemory) G(vkBindImageMemory) G(vkCreateImageView)
G(vkCreateBuffer) G(vkGetBufferMemoryRequirements) G(vkBindBufferMemory) G(vkMapMemory)
G(vkCreateShaderModule) G(vkCreateDescriptorSetLayout) G(vkCreatePipelineLayout) G(vkCreateComputePipelines)
G(vkCreateDescriptorPool) G(vkAllocateDescriptorSets) G(vkUpdateDescriptorSets) G(vkCmdPipelineBarrier)
G(vkCmdCopyBufferToImage) G(vkCmdCopyImageToBuffer) G(vkCmdBindPipeline) G(vkCmdBindDescriptorSets)
G(vkCmdDispatch) G(vkDestroyDevice) G(vkDestroyInstance)

static VkPhysicalDevice phys;
static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memp;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags f)
{
    for (uint32_t i = 0; i < memp.memoryTypeCount; i++)
        if ((bits >> i & 1u) && (memp.memoryTypes[i].propertyFlags & f) == f) return i;
    fprintf(stderr, "no memory type\n"); exit(2);
}
static void* buffer(VkBuffer* b, VkDeviceSize n, VkBufferUsageFlags u)
{
    VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u };
    pvkCreateBuffer(dev, &ci, NULL, b);
    VkMemoryRequirements r; pvkGetBufferMemoryRequirements(dev, *b, &r);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size,
        .memoryTypeIndex = memtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VkDeviceMemory m; pvkAllocateMemory(dev, &ai, NULL, &m); pvkBindBufferMemory(dev, *b, m, 0);
    void* p; pvkMapMemory(dev, m, 0, n, 0, &p);
    return p;
}
static void image(VkImage* im, VkImageView* v, VkFormat f, VkImageUsageFlags u, VkImageAspectFlags a)
{
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f,
        .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u };
    if (pvkCreateImage(dev, &ci, NULL, im)) { fprintf(stderr, "image\n"); exit(2); }
    VkMemoryRequirements r; pvkGetImageMemoryRequirements(dev, *im, &r);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size,
        .memoryTypeIndex = memtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VkDeviceMemory m; pvkAllocateMemory(dev, &ai, NULL, &m); pvkBindImageMemory(dev, *im, m, 0);
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *im,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f, .subresourceRange = { a, 0, 1, 0, 1 } };
    pvkCreateImageView(dev, &vi, NULL, v);
}

/* A camera as CView stores it: axes as rows, then the eye. Yaw about the
 * world's up (y), looking down -z of its own frame (GL). */
static void cview_rows(double yaw, double pitch, const double eye[3], float rows[16])
{
    const double cy = cos(yaw), sy = sin(yaw), cp = cos(pitch), sp = sin(pitch);
    const double right[3] = { cy, 0.0, -sy };
    const double fwd[3] = { -sy * cp, sp, -cy * cp };            /* where it looks */
    const double up[3] = { right[1] * fwd[2] - right[2] * fwd[1], right[2] * fwd[0] - right[0] * fwd[2],
                           right[0] * fwd[1] - right[1] * fwd[0] };
    for (int i = 0; i < 3; i++) {
        rows[0 + i] = (float)right[i]; rows[4 + i] = (float)up[i]; rows[8 + i] = (float)-fwd[i];
        rows[12 + i] = (float)eye[i];
    }
    rows[3] = rows[7] = rows[11] = 0.0f; rows[15] = 1.0f;
}
/* GL perspective (clip z in -w..w), as the guest would store it. */
static void cview_proj(double tan_x, double tan_y, double n, double f, int row_vector, float pm[16])
{
    double c[4][4] = { { 0 } };   /* c[r][col], column form: clip = c * v */
    c[0][0] = 1.0 / tan_x; c[1][1] = 1.0 / tan_y;
    c[2][2] = -(f + n) / (f - n); c[2][3] = -2.0 * f * n / (f - n);
    c[3][2] = -1.0;
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++) pm[r * 4 + k] = (float)(row_vector ? c[k][r] : c[r][k]);
}

static void apply(const m4* m, const double v[4], double o[4])
{
    for (int r = 0; r < 4; r++) { o[r] = 0.0; for (int k = 0; k < 4; k++) o[r] += m->m[k * 4 + r] * v[k]; }
}

int main(void)
{
    void* lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) { fprintf(stderr, "no libvulkan\n"); return 2; }
    gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    pvkCreateInstance = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst;
    if (pvkCreateInstance(&ici, NULL, &inst)) { fprintf(stderr, "no instance\n"); return 2; }
#define GI(n) p##n = (PFN_##n)gipa(inst, #n);
    GI(vkEnumeratePhysicalDevices) GI(vkGetPhysicalDeviceQueueFamilyProperties) GI(vkGetPhysicalDeviceMemoryProperties)
    GI(vkGetPhysicalDeviceFeatures) GI(vkGetPhysicalDeviceProperties) GI(vkCreateDevice) GI(vkGetDeviceProcAddr) GI(vkDestroyInstance)
    uint32_t n = 1;
    pvkEnumeratePhysicalDevices(inst, &n, &phys);
    if (!n) { fprintf(stderr, "no GPU\n"); return 2; }
    VkPhysicalDeviceProperties pp; pvkGetPhysicalDeviceProperties(phys, &pp);
    pvkGetPhysicalDeviceMemoryProperties(phys, &memp);
    VkPhysicalDeviceFeatures have, want = { 0 };
    pvkGetPhysicalDeviceFeatures(phys, &have);
    want.shaderStorageImageExtendedFormats = have.shaderStorageImageExtendedFormats;
    uint32_t nq = 16, qf = 0; VkQueueFamilyProperties q[16];
    pvkGetPhysicalDeviceQueueFamilyProperties(phys, &nq, q);
    while (qf < nq && !(q[qf].queueFlags & VK_QUEUE_COMPUTE_BIT)) qf++;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qf,
                                    .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
                               .pQueueCreateInfos = &qci, .pEnabledFeatures = &want };
    if (pvkCreateDevice(phys, &dci, NULL, &dev)) { fprintf(stderr, "no device\n"); return 2; }
#define GD(n) p##n = (PFN_##n)pvkGetDeviceProcAddr(dev, #n);
    GD(vkGetDeviceQueue) GD(vkCreateCommandPool) GD(vkAllocateCommandBuffers) GD(vkBeginCommandBuffer)
    GD(vkEndCommandBuffer) GD(vkQueueSubmit) GD(vkQueueWaitIdle) GD(vkCreateImage) GD(vkGetImageMemoryRequirements)
    GD(vkAllocateMemory) GD(vkBindImageMemory) GD(vkCreateImageView) GD(vkCreateBuffer) GD(vkGetBufferMemoryRequirements)
    GD(vkBindBufferMemory) GD(vkMapMemory) GD(vkCreateShaderModule) GD(vkCreateDescriptorSetLayout)
    GD(vkCreatePipelineLayout) GD(vkCreateComputePipelines) GD(vkCreateDescriptorPool) GD(vkAllocateDescriptorSets)
    GD(vkUpdateDescriptorSets) GD(vkCmdPipelineBarrier) GD(vkCmdCopyBufferToImage) GD(vkCmdCopyImageToBuffer)
    GD(vkCmdBindPipeline) GD(vkCmdBindDescriptorSets) GD(vkCmdDispatch) GD(vkDestroyDevice)
    printf("GPU: %s\n", pp.deviceName);
    VkQueue queue; pvkGetDeviceQueue(dev, qf, 0, &queue);

    VkImage zimg, mvimg, dimg, rimg; VkImageView zview, mvview, dview, rview;
    image(&zimg, &zview, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    image(&mvimg, &mvview, VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    image(&dimg, &dview, VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    image(&rimg, &rview, VK_FORMAT_R8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);   /* the reactive mask: unchecked here */
    VkBuffer zbuf, mvbuf, dbuf, ubuf;
    float* zp = buffer(&zbuf, W * H * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    uint16_t* mvp = buffer(&mvbuf, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    float* dp = buffer(&dbuf, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    float* u = buffer(&ubuf, 2048, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);

    VkShaderModuleCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof ups_mv_spv, .pCode = ups_mv_spv };
    VkShaderModule sm; pvkCreateShaderModule(dev, &si, NULL, &sm);
    VkDescriptorSetLayoutBinding b[6] = {
        { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },   /* the HUD's depth: unused here */
        { 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
    VkDescriptorSetLayoutCreateInfo lci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 6, .pBindings = b };
    VkDescriptorSetLayout dsl; pvkCreateDescriptorSetLayout(dev, &lci, NULL, &dsl);
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    VkPipelineLayout pl; pvkCreatePipelineLayout(dev, &plci, NULL, &pl);
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" },
        .layout = pl };
    VkPipeline pipe;
    if (pvkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe)) { fprintf(stderr, "pipeline\n"); return 2; }
    VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2 }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 } };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 3, .pPoolSizes = ps };
    VkDescriptorPool pool; pvkCreateDescriptorPool(dev, &dpi, NULL, &pool);
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    VkDescriptorSet set; pvkAllocateDescriptorSets(dev, &dai, &set);
    VkDescriptorImageInfo ii[6] = { { 0, zview, VK_IMAGE_LAYOUT_GENERAL }, { 0, mvview, VK_IMAGE_LAYOUT_GENERAL }, { 0, dview, VK_IMAGE_LAYOUT_GENERAL },
                                    { 0, 0, VK_IMAGE_LAYOUT_GENERAL }, { 0, zview, VK_IMAGE_LAYOUT_GENERAL }, { 0, rview, VK_IMAGE_LAYOUT_GENERAL } };
    VkDescriptorBufferInfo bi = { ubuf, 0, 2048 };
    VkWriteDescriptorSet wr[6];
    for (uint32_t i = 0; i < 6; i++)
        wr[i] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = i, .descriptorCount = 1,
            .descriptorType = b[i].descriptorType, .pImageInfo = i != 3 ? &ii[i] : NULL, .pBufferInfo = i == 3 ? &bi : NULL };
    pvkUpdateDescriptorSets(dev, 6, wr, 0, NULL);
    VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qf };
    VkCommandPool cpool; pvkCreateCommandPool(dev, &cpci, NULL, &cpool);

    int fails = 0;
    /* layout 0 row-vector (as inFAMOUS stores it), 1 column-vector; viewport y down or up.
     * Case 4: case 0 plus an object that moved on its own (a region with its
     * own reprojection, as the mod finds for Cole). */
    for (int cs = 0; cs < 5; cs++) {
        const int obj = cs == 4;
        const int rowv = !(cs & 1) || obj, yflip = obj ? 0 : cs >> 1;
        const double tan_y = tan(0.5 * 1.05), tan_x = tan_y * 16.0 / 9.0, zn = 0.5, zf = 2000.0;
        const double eye0[3] = { 100.0, 20.0, -300.0 }, eye1[3] = { 100.6, 20.1, -300.4 };   /* moved */
        float r0[16], r1[16], pm[16];
        cview_rows(0.30, -0.05, eye0, r0);           /* previous */
        cview_rows(0.33, -0.07, eye1, r1);           /* now: turned and moved */
        cview_proj(tan_x, tan_y, zn, zf, rowv, pm);
        m4 c0, c1; double z0[3], z1[3]; int lay;
        if (!ups_camera_from_cview(r0, pm, &c0, z0, &lay) || !ups_camera_from_cview(r1, pm, &c1, z1, &lay)) {
            printf("case %d: projection not recognised\n", cs); fails++; continue;
        }
        float reproj[16];
        ups_reproj(&c1, &c0, reproj);
        /* inFAMOUS's viewport: 1280x720 guest, RSX scale/translate -> xf. */
        const double vs[3] = { 640.0, yflip ? 360.0 : -360.0, 0.5 }, vt[3] = { 640.0, 360.0, 0.5 };
        const double xf[8] = { vs[0] / 640.0, -(vs[1] / 360.0), vs[2], 0, (vt[0] - 640.0) / 640.0, -((vt[1] - 360.0) / 360.0), vt[2], 0 };
        const double jx = 0.3125, jy = -0.2222;   /* this frame's jitter, render pixels */
        const double jnx = 2.0 * jx / W, jny = 2.0 * jy / H;
        const double nz = ups_view_depth(z1, 0.0, xf[2], xf[6]), fz = ups_view_depth(z1, 1.0, xf[2], xf[6]);
        /* The surface: per pixel, a view depth; its world point; its depth value. */
        m4 inv1; m4_inv(&c1, &inv1);
        /* The object went +delta (world units) since the previous frame. */
        static const double orect[4] = { -0.5, -0.5, 0.0, 0.5 }, delta[3] = { 1.5, -0.8, 0.6 };
        m4 tback = { { 1,0,0,0, 0,1,0,0, 0,0,1,0, -delta[0],-delta[1],-delta[2],1 } };
        const m4 c0t = m4_mul(&c0, &tback), objm = m4_mul(&c0t, &inv1);
        uint32_t nobj_px = 0;
        static double want[W * H][2], wdep[W * H];
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = 0; x < W; x++) {
                const double hx = (x + 0.5) / W * 2.0 - 1.0, hy = (y + 0.5) / H * 2.0 - 1.0;
                const double gx = (hx - xf[4] - jnx) / xf[0], gy = (hy - xf[5] - jny) / xf[1];
                const double vz = 4.0 + 30.0 * (0.5 + 0.5 * sin(x * 0.05) * cos(y * 0.07)) + (x > W / 2 ? 200.0 : 0.0);
                /* GL: clip z = A(-vz) + B, w = vz */
                const double cz = -(zf + zn) / (zf - zn) * -vz - 2.0 * zf * zn / (zf - zn), gz = cz / vz;
                const double d = gz * xf[2] + xf[6];
                zp[y * W + x] = (float)d;
                const double g[4] = { gx, gy, gz, 1.0 };
                double wp[4], p0[4];
                apply(&inv1, g, wp);
                const int in_obj = obj && gx >= orect[0] && gx <= orect[2] && gy >= orect[1] && gy <= orect[3];
                if (in_obj) { for (int k = 0; k < 3; k++) wp[k] -= delta[k] * wp[3]; nobj_px++; }
                apply(&c0, wp, p0);
                const double ph[2] = { p0[0] / p0[3] * xf[0] + xf[4], p0[1] / p0[3] * xf[1] + xf[5] };
                want[y * W + x][0] = (ph[0] - (hx - jnx)) * 0.5;
                want[y * W + x][1] = (ph[1] - (hy - jny)) * 0.5;
                wdep[y * W + x] = fz * (vz - nz) / (vz * (fz - nz));
            }
        memset(u, 0, 2048);
        memcpy(u, reproj, 64);
        u[16] = (float)xf[0]; u[17] = (float)xf[1]; u[18] = (float)xf[2];
        u[20] = (float)(xf[4] + jnx); u[21] = (float)(xf[5] + jny); u[22] = (float)xf[6];
        u[24] = (float)xf[4]; u[25] = (float)xf[5]; u[26] = (float)xf[6];
        u[28] = (float)z1[0]; u[29] = (float)z1[1]; u[30] = (float)z1[2]; u[31] = 1.0f;
        u[32] = (float)nz; u[33] = (float)fz;
        int32_t* sz = (int32_t*)(u + 36); sz[0] = W; sz[1] = H; sz[2] = W; sz[3] = H;
        u[40] = 1.0f; u[41] = 1.0f;
        if (obj) {   /* nobj at int 44, rects at 48, depth ranges at 112, matrices at 176 */
            ((int32_t*)u)[44] = 1;
            for (int k = 0; k < 4; k++) u[48 + k] = (float)orect[k];
            u[112] = -10.0f; u[113] = 10.0f;
            for (int k = 0; k < 16; k++) u[176 + k] = (float)objm.m[k];
        }

        VkCommandBuffer cb;
        VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cpool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
        pvkAllocateCommandBuffers(dev, &cai, &cb);
        VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        pvkBeginCommandBuffer(cb, &cbi);
        VkImageMemoryBarrier ib[4];
        const VkImage ims[4] = { zimg, mvimg, dimg, rimg };
        for (int i = 0; i < 4; i++)
            ib[i] = (VkImageMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = ~0u, .dstQueueFamilyIndex = ~0u,
                .image = ims[i], .subresourceRange = { i ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 } };
        pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 4, ib);
        VkBufferImageCopy rc = { .imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
        pvkCmdCopyBufferToImage(cb, zbuf, zimg, VK_IMAGE_LAYOUT_GENERAL, 1, &rc);
        VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                               .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT };
        pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        pvkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        pvkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
        pvkCmdDispatch(cb, (W + 7) / 8, (H + 7) / 8, 1);
        pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        VkBufferImageCopy oc = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
        pvkCmdCopyImageToBuffer(cb, mvimg, VK_IMAGE_LAYOUT_GENERAL, mvbuf, 1, &oc);
        pvkCmdCopyImageToBuffer(cb, dimg, VK_IMAGE_LAYOUT_GENERAL, dbuf, 1, &oc);
        pvkEndCommandBuffer(cb);
        VkSubmitInfo sub = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
        pvkQueueSubmit(queue, 1, &sub, VK_NULL_HANDLE);
        pvkQueueWaitIdle(queue);

        double maxe = 0.0, sume = 0.0, maxd = 0.0, maxmv = 0.0;
        for (uint32_t i = 0; i < W * H; i++) {
            float got[2];
            for (int k = 0; k < 2; k++) {   /* half -> float */
                const uint16_t h = mvp[i * 2 + k];
                const uint32_t s = (h >> 15) & 1u, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? ldexpf((float)m, -24) : ldexpf((float)(m | 1024u), (int)e - 25);
                got[k] = s ? -v : v;
            }
            const double ex = (got[0] - want[i][0]) * W, ey = (got[1] - want[i][1]) * H;   /* pixels */
            const double e = sqrt(ex * ex + ey * ey);
            maxe = e > maxe ? e : maxe; sume += e;
            const double mvl = sqrt(want[i][0] * want[i][0] * W * W + want[i][1] * want[i][1] * H * H);
            maxmv = mvl > maxmv ? mvl : maxmv;
            const double de = fabs(dp[i] - wdep[i]);
            maxd = de > maxd ? de : maxd;
        }
        const int ok = maxe < 0.05 && maxd < 1e-4;
        if (obj) printf("case %d: an object moving on its own over %u pixels\n", cs, nobj_px);
        printf("case %d (%s-vector projection, viewport y %s): vectors up to %.2f px, error max %.4f px mean %.5f px; "
               "depth error max %.2e -> %s\n", cs, rowv ? "row" : "column", yflip ? "up" : "down", maxmv, maxe, sume / (W * H),
               maxd, ok ? "ok" : "FAIL");
        fails += !ok;
    }
    pvkDestroyDevice(dev, NULL);
    pvkDestroyInstance(inst, NULL);
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
