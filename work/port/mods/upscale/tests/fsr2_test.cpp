/* Offline test of the mod's FSR 2 / FSR 3.1 paths (argument: fsr2 or fsr3) (upscale_fsr2.cpp: the vendored SDK,
 * the generated passes and their resource tables, the instance-function
 * shims) on this machine's GPU. No game.
 *
 * A still, finely detailed picture is "drawn" at 640x360 with the mod's
 * Halton jitter (each render pixel samples the picture at its centre minus
 * the jitter, as a projection offset does) and handed to FSR 2 for 1280x720,
 * with zero motion and a flat depth, frame after frame. After 48 frames FSR 2's
 * output is compared with the picture sampled at 1280x720 directly, next to a
 * plain bilinear enlargement of one unjittered frame. Passing: FSR 2 runs
 * without a Vulkan error, its output is finite, and it is closer to the
 * reference than bilinear -- with the jitter's sign as given; the flipped sign
 * is run too, and the log says which one reconstructs (the mod's convention
 * must be the better one).
 *
 *   sh run_fsr2_test.sh [fsr2|fsr3|fsr4]
 * FSR_TEST_SIGNS=4 also tries the x sign. FSR 4 needs AMD's DLLs (upscale_fsr4.cpp; SKIP without them).
 */
#define VK_NO_PROTOTYPES 1
#include "../upscale_backend.h"
#include "../upscale_internal.h"

#include <dlfcn.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

/* FSR_TEST_DW/DH set the output size (render = half): the GPU time is read at 2560x1600 too. */
static uint32_t RW = 640, RH = 360, DW = 1280, DH = 720;

static PFN_vkGetInstanceProcAddr gipa;
ups_config g_ups_cfg;   /* upscale_mod.c's, which this test does not link */
#define G(n) static PFN_##n p##n;
G(vkCreateInstance) G(vkEnumeratePhysicalDevices) G(vkGetPhysicalDeviceQueueFamilyProperties)
G(vkGetPhysicalDeviceMemoryProperties) G(vkGetPhysicalDeviceFeatures) G(vkCreateDevice) G(vkGetDeviceProcAddr)
G(vkGetDeviceQueue) G(vkCreateCommandPool) G(vkAllocateCommandBuffers) G(vkBeginCommandBuffer) G(vkEndCommandBuffer)
G(vkQueueSubmit) G(vkQueueWaitIdle) G(vkCreateImage) G(vkGetImageMemoryRequirements) G(vkAllocateMemory)
G(vkBindImageMemory) G(vkCreateImageView) G(vkCreateBuffer) G(vkGetBufferMemoryRequirements) G(vkBindBufferMemory)
G(vkMapMemory) G(vkCmdPipelineBarrier) G(vkCmdCopyBufferToImage) G(vkCmdCopyImageToBuffer) G(vkResetCommandBuffer)
G(vkDeviceWaitIdle) G(vkGetPhysicalDeviceProperties) G(vkCreateQueryPool) G(vkCmdResetQueryPool) G(vkCmdWriteTimestamp) G(vkGetQueryPoolResults)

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
    VkBufferCreateInfo ci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, n, u };
    pvkCreateBuffer(dev, &ci, nullptr, b);
    VkMemoryRequirements r; pvkGetBufferMemoryRequirements(dev, *b, &r);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size,
        memtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VkDeviceMemory m; pvkAllocateMemory(dev, &ai, nullptr, &m); pvkBindBufferMemory(dev, *b, m, 0);
    void* p; pvkMapMemory(dev, m, 0, n, 0, &p);
    return p;
}
static ups_img image(VkFormat f, uint32_t w, uint32_t h)
{
    ups_img i = {};
    VkImageCreateInfo ci = {};
    ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO; ci.imageType = VK_IMAGE_TYPE_2D; ci.format = f;
    ci.extent = { w, h, 1 }; ci.mipLevels = 1; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (pvkCreateImage(dev, &ci, nullptr, &i.image)) { fprintf(stderr, "image\n"); exit(2); }
    VkMemoryRequirements r; pvkGetImageMemoryRequirements(dev, i.image, &r);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, memtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VkDeviceMemory m; pvkAllocateMemory(dev, &ai, nullptr, &m); pvkBindImageMemory(dev, i.image, m, 0);
    VkImageViewCreateInfo vi = {};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO; vi.image = i.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = f; vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    pvkCreateImageView(dev, &vi, nullptr, &i.view);
    i.format = f; i.w = w; i.h = h;
    return i;
}
/* The picture, in display pixels: rings and stripes finer than a render pixel. */
static float picture(double x, double y, int c)
{
    static const double fq = getenv("FSR_TEST_FREQ") ? atof(getenv("FSR_TEST_FREQ")) : 1.0;   /* detail scale: 1 = as shipped */
    x = 640.0 + (x - 640.0) * fq; y = 360.0 + (y - 360.0) * fq;
    const double r = std::sqrt((x - 640.0) * (x - 640.0) + (y - 360.0) * (y - 360.0));
    const double v = 0.5 + 0.25 * std::sin(r * 0.9 + c) + 0.25 * std::sin(x * 0.35 + 0.7 * c) * std::cos(y * 0.21);
    return (float)(v < 0 ? 0 : v > 1 ? 1 : v);
}
static void barrier(VkCommandBuffer cb, VkImage im, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = {};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
    b.oldLayout = from; b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im; b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

int main(int argc, char** argv)
{
    if (getenv("FSR_TEST_DW")) { DW = (uint32_t)atoi(getenv("FSR_TEST_DW")); DH = (uint32_t)atoi(getenv("FSR_TEST_DH")); RW = DW / 2; RH = DH / 2; }
    const ups_backend* B = argc > 1 && !strcmp(argv[1], "fsr3") ? &ups_backend_fsr3
                         : argc > 1 && !strcmp(argv[1], "fsr4") ? &ups_backend_fsr4 : &ups_backend_fsr2;
    printf("%s\n", B->name);
    g_ups_cfg.method = B == &ups_backend_fsr4 ? UPS_FSR4 : B == &ups_backend_fsr3 ? UPS_FSR3 : UPS_FSR2;
    void* lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) { fprintf(stderr, "no libvulkan\n"); return 2; }
    gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    pvkCreateInstance = (PFN_vkCreateInstance)gipa(nullptr, "vkCreateInstance");
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "fsr2_test", 0, nullptr, 0, VK_API_VERSION_1_0 };
    const char* iext[16]; uint32_t niext = 0;
    if (B->instance_setup) B->instance_setup(&app.apiVersion, iext, &niext, 16, gipa);
    VkInstanceCreateInfo ici = {}; ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO; ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = niext; ici.ppEnabledExtensionNames = iext;
    VkInstance inst;
    if (pvkCreateInstance(&ici, nullptr, &inst)) return 2;
#define GI(n) p##n = (PFN_##n)gipa(inst, #n);
    GI(vkEnumeratePhysicalDevices) GI(vkGetPhysicalDeviceQueueFamilyProperties) GI(vkGetPhysicalDeviceMemoryProperties)
    GI(vkGetPhysicalDeviceFeatures) GI(vkGetPhysicalDeviceProperties) GI(vkCreateDevice) GI(vkGetDeviceProcAddr)
    uint32_t n = 1; VkPhysicalDevice phys;
    pvkEnumeratePhysicalDevices(inst, &n, &phys);
    pvkGetPhysicalDeviceMemoryProperties(phys, &memp);
    VkPhysicalDeviceFeatures have, want = {};
    pvkGetPhysicalDeviceFeatures(phys, &have);
    /* What the mod asks of the port's device (upscale_vk.c ups_vk_device_setup). */
    want.shaderStorageImageExtendedFormats = have.shaderStorageImageExtendedFormats;
    want.shaderStorageImageWriteWithoutFormat = have.shaderStorageImageWriteWithoutFormat;
    want.shaderStorageImageReadWithoutFormat = have.shaderStorageImageReadWithoutFormat;
    uint32_t nq = 16, qf = 0; VkQueueFamilyProperties q[16];
    pvkGetPhysicalDeviceQueueFamilyProperties(phys, &nq, q);
    while (qf < nq && !(q[qf].queueFlags & VK_QUEUE_COMPUTE_BIT)) qf++;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, qf, 1, &prio };
    VkDeviceCreateInfo dci = {}; dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci; dci.pEnabledFeatures = &want;
    /* As upscale_vk.c ups_vk_device_setup: the backend's extensions and feature chain. */
    const char* dext[32]; uint32_t ndext = 0; void* pnext = nullptr;
    if (B->device_setup) B->device_setup(phys, inst, gipa, dext, &ndext, 32);
    if (B->device_features) B->device_features(phys, inst, gipa, &have, &want, dext, &ndext, 32, &pnext);
    dci.enabledExtensionCount = ndext; dci.ppEnabledExtensionNames = dext; dci.pNext = pnext;
    if (pvkCreateDevice(phys, &dci, nullptr, &dev)) return 2;
#define GD(n) p##n = (PFN_##n)pvkGetDeviceProcAddr(dev, #n);
    GD(vkGetDeviceQueue) GD(vkCreateCommandPool) GD(vkAllocateCommandBuffers) GD(vkBeginCommandBuffer)
    GD(vkEndCommandBuffer) GD(vkQueueSubmit) GD(vkQueueWaitIdle) GD(vkCreateImage) GD(vkGetImageMemoryRequirements)
    GD(vkAllocateMemory) GD(vkBindImageMemory) GD(vkCreateImageView) GD(vkCreateBuffer) GD(vkGetBufferMemoryRequirements)
    GD(vkBindBufferMemory) GD(vkMapMemory) GD(vkCmdPipelineBarrier) GD(vkCmdCopyBufferToImage) GD(vkCmdCopyImageToBuffer)
    GD(vkResetCommandBuffer) GD(vkDeviceWaitIdle) GD(vkCreateQueryPool) GD(vkCmdResetQueryPool) GD(vkCmdWriteTimestamp) GD(vkGetQueryPoolResults)
    VkQueue queue; pvkGetDeviceQueue(dev, qf, 0, &queue);
    VkQueryPool qp; { VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, 2 }; pvkCreateQueryPool(dev, &qi, nullptr, &qp); }
    VkPhysicalDeviceProperties pp; pvkGetPhysicalDeviceProperties(phys, &pp); const double tick_ns = pp.limits.timestampPeriod;
    double gpu_ms = 0; int gpu_n = 0;
    VkCommandPoolCreateInfo cpi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                    VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qf };
    VkCommandPool pool; pvkCreateCommandPool(dev, &cpi, nullptr, &pool);
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer cb; pvkAllocateCommandBuffers(dev, &cai, &cb);

    ups_img color = image(VK_FORMAT_R8G8B8A8_UNORM, RW, RH), depth = image(VK_FORMAT_R32_SFLOAT, RW, RH);
    ups_img mv = image(VK_FORMAT_R16G16_SFLOAT, RW, RH), out = image(VK_FORMAT_R8G8B8A8_UNORM, DW, DH);
    VkBuffer cbuf, dbuf, mbuf, obuf;
    uint8_t* cp = (uint8_t*)buffer(&cbuf, RW * RH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    float* dp = (float*)buffer(&dbuf, RW * RH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    uint16_t* mp = (uint16_t*)buffer(&mbuf, RW * RH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    uint8_t* op = (uint8_t*)buffer(&obuf, DW * DH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    for (uint32_t i = 0; i < RW * RH; i++) { dp[i] = 0.5f; mp[2 * i] = mp[2 * i + 1] = 0; }

    const ups_vk_dev vd = { inst, phys, dev, qf, gipa, pvkGetDeviceProcAddr };
    { char why[96] = ""; if (B->probe && !B->probe(&vd, why)) { printf("SKIP: %s cannot run here: %s\n", B->name, why); return 0; } }
    /* The reference, and bilinear from one unjittered frame. */
    std::vector<float> ref(DW * DH * 3), bil(DW * DH * 3);
    std::vector<float> lo(RW * RH * 3);
    for (uint32_t y = 0; y < RH; y++) for (uint32_t x = 0; x < RW; x++) for (int c = 0; c < 3; c++)
        lo[(y * RW + x) * 3 + c] = picture((x + 0.5) * 2.0, (y + 0.5) * 2.0, c);
    for (uint32_t y = 0; y < DH; y++) for (uint32_t x = 0; x < DW; x++) for (int c = 0; c < 3; c++) {
        ref[(y * DW + x) * 3 + c] = picture(x + 0.5, y + 0.5, c);
        const double sx = (x + 0.5) / 2.0 - 0.5, sy = (y + 0.5) / 2.0 - 0.5;
        int x0 = (int)std::floor(sx), y0 = (int)std::floor(sy);
        const double fx = sx - x0, fy = sy - y0;
        auto at = [&](int xx, int yy) { xx = xx < 0 ? 0 : xx >= (int)RW ? RW - 1 : xx; yy = yy < 0 ? 0 : yy >= (int)RH ? RH - 1 : yy;
                                        return lo[(yy * RW + xx) * 3 + c]; };
        bil[(y * DW + x) * 3 + c] = (float)((at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) +
                                            (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy);
    }
    auto psnr = [&](const std::vector<float>& a) {
        double se = 0; for (size_t i = 0; i < a.size(); i++) { const double d = a[i] - ref[i]; se += d * d; }
        return 10.0 * std::log10(1.0 / (se / a.size()));
    };
    const double p_bil = psnr(bil);
    printf("bilinear from one frame: %.2f dB\n", p_bil);

    int fails = 0;
    /* sign: 0 as the mod hands it, 1 y flipped, 2 x flipped, 3 both. The still picture's output should not move:
     * the mean |frame - frame before| over the last 16 frames is the shimmer the jitter leaves. */
    double results[4] = { 0, 0, 0, 0 }, shimmer[4] = { 0, 0, 0, 0 };
    const int nsign = getenv("FSR_TEST_SIGNS") ? atoi(getenv("FSR_TEST_SIGNS")) : 2;
    std::vector<uint8_t> prev_out(DW * DH * 4);
    for (int sign = 0; sign < nsign; sign++) {
        const float sy = sign & 1 ? -1.0f : 1.0f, sx = sign & 2 ? -1.0f : 1.0f;
        if (B->create(&vd, DW, DH)) { printf("FAIL: context\n"); return 1; }
        const uint32_t phases = ups_jitter_phases(2.0f);
        const uint32_t nf = getenv("FSR_TEST_FRAMES") ? (uint32_t)atoi(getenv("FSR_TEST_FRAMES")) : 48u;
        for (uint32_t f = 0; f < nf; f++) {
            const uint32_t i = f % phases + 1u;
            const float jx = ups_halton(i, 2u) - 0.5f, jy = ups_halton(i, 3u) - 0.5f;
            /* The draws were offset by (jx, jy) render pixels: pixel p shows the picture at p + 0.5 - j. */
            for (uint32_t y = 0; y < RH; y++) for (uint32_t x = 0; x < RW; x++) for (int c = 0; c < 3; c++)
                cp[(y * RW + x) * 4 + c] = (uint8_t)(picture((x + 0.5 - jx) * 2.0, (y + 0.5 - jy) * 2.0, c) * 255.0f + 0.5f);
            for (uint32_t k = 0; k < RW * RH; k++) cp[k * 4 + 3] = 255;
            pvkResetCommandBuffer(cb, 0);
            VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            pvkBeginCommandBuffer(cb, &bi);
            /* As the mod hands them over: inputs rewritten from UNDEFINED, GENERAL. */
            for (ups_img* im : { &color, &depth, &mv }) barrier(cb, im->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
            if (!f) barrier(cb, out.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
            VkBufferImageCopy r = {}; r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; r.imageExtent = { RW, RH, 1 };
            pvkCmdCopyBufferToImage(cb, cbuf, color.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
            pvkCmdCopyBufferToImage(cb, dbuf, depth.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
            pvkCmdCopyBufferToImage(cb, mbuf, mv.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
            for (ups_img* im : { &color, &depth, &mv }) barrier(cb, im->image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
            ups_dispatch d = {};
            d.cb = cb; d.color = color; d.depth = depth; d.motion = mv; d.output = out;
            d.render_w = RW; d.render_h = RH; d.jitter_x = jx * sx; d.jitter_y = jy * sy;
            d.mv_scale_x = (float)RW; d.mv_scale_y = (float)RH;
            d.near_z = 0.1f; d.far_z = 1000.0f; d.fov_y = 1.0f; d.sharpness = 0.0f; d.dt_ms = 16.7f; d.reset = f == 0;
            pvkCmdResetQueryPool(cb, qp, 0, 2); pvkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, qp, 0);
            if (B->dispatch(&d)) { printf("FAIL: dispatch\n"); return 1; }
            pvkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, qp, 1);
            if (f + 17 >= nf) {
                barrier(cb, out.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
                VkBufferImageCopy o = {}; o.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; o.imageExtent = { DW, DH, 1 };
                pvkCmdCopyImageToBuffer(cb, out.image, VK_IMAGE_LAYOUT_GENERAL, obuf, 1, &o);
            }
            pvkEndCommandBuffer(cb);
            VkSubmitInfo si = {}; si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; si.commandBufferCount = 1; si.pCommandBuffers = &cb;
            if (pvkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE) || pvkQueueWaitIdle(queue)) { printf("FAIL: submit/wait (device lost?)\n"); return 1; }
            if (f + 17 >= nf) {
                if (f + 17 > nf) { double sd = 0; for (uint32_t k = 0; k < DW * DH * 4; k++) if (k % 4 != 3) sd += std::abs((int)op[k] - (int)prev_out[k]); shimmer[sign] += sd / (DW * DH * 3.0) / 16.0; }
                memcpy(prev_out.data(), op, DW * DH * 4);
            }
            { uint64_t t[2]; if (f >= 8 && !pvkGetQueryPoolResults(dev, qp, 0, 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT)) { gpu_ms += (t[1] - t[0]) * tick_ns * 1e-6; gpu_n++; } }
        }
        if (!sign && gpu_n) printf("%s: %.3f ms/frame on the GPU (%u -> %u wide, %d frames)\n", B->name, gpu_ms / gpu_n, RW, DW, gpu_n);
        std::vector<float> got(DW * DH * 3);
        for (uint32_t k = 0; k < DW * DH; k++) for (int c = 0; c < 3; c++) got[k * 3 + c] = op[k * 4 + c] / 255.0f;
        double mean = 0; for (float v : got) mean += v; mean /= got.size();
        results[sign] = psnr(got);
        static const char* const sname[4] = { "as the mod hands it", "y flipped", "x flipped", "x and y flipped" };
        printf("%s, %u frames, jitter %s: %.2f dB (mean %.3f), shimmer %.3f (0..255, mean |frame - frame before|, last 16)\n",
               B->name, nf, sname[sign], results[sign], mean, shimmer[sign]);
        if (!(mean > 0.2 && mean < 0.8)) { printf("FAIL: output is not the picture\n"); fails++; }
        if (sign == 0) {   /* a look at it */
            FILE* fo = fopen(getenv("FSR2_TEST_PPM") ? getenv("FSR2_TEST_PPM") : "/dev/null", "wb");
            if (fo) { fprintf(fo, "P6\n%u %u\n255\n", DW, DH); for (uint32_t k = 0; k < DW * DH; k++) fwrite(op + k * 4, 1, 3, fo); fclose(fo); }
        }
        pvkDeviceWaitIdle(dev);
        B->destroy();
    }
    if (!(results[0] > p_bil + 0.5)) { printf("FAIL: %s is not better than bilinear\n", B->name); fails++; }
    for (int k = 1; k < nsign; k++) if (!(results[0] >= results[k])) { printf("FAIL: the flipped jitter reconstructs better: the mod's sign is wrong\n"); fails++; }
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
