/* FSR 4 (AMD FSR Upscaling 4.1.2, the ML upscaler) behind the mod's pass
 * (upscale_backend.h), through AMD's FidelityFX API (FSR SDK 2.4: ffxCreateContext /
 * ffxQuery / ffxDispatch, headers vendored in third_party/ffx_api, MIT). Nothing
 * of AMD's binaries is in the repository or compiled in: the SDK's signed DLLs
 * (amd_fidelityfx_loader_vk.dll + amd_fidelityfx_upscaler_vk.dll, MIT per the
 * SDK's license.md) are loaded at run time from a directory the user supplies.
 *
 *   Linux    libffx_vk_linux.so (github.com/DuIslingr/ffx-vk-linux, MIT) is a
 *            small PE loader that runs those DLLs in this process, on the
 *            game's own Vulkan device, and exports AMD's ffx* functions plus
 *            ffxvkLoad(dir). Found beside the executable, through
 *            PS3RECOMP_FFXVK_LIB, or in work/build-deps.
 *   Windows  the loader DLL is LoadLibrary'd and its ffx* exports resolved.
 *
 * The DLL directory: PS3RECOMP_FSR4_DIR, else <exe dir>/fsr4, else the exe's
 * own directory, else work/build-deps/amd-fsr-sdk-2.4.0.
 *
 * The context asks for AMD's 4.x provider explicitly (ffxOverrideVersion from
 * ffxQueryDescGetVersions, the SDK 2.4 upscale-version description in the
 * chain); with no 4.x on offer (an NVIDIA/Intel GPU, a DLL without it) the
 * probe says so and the mod falls back to FSR 3.1, as for any method that
 * cannot run. The inputs are FSR 3.1's: render-size colour, 0..1 depth, UV
 * motion vectors without the jitter, the reactive mask.
 *
 * Options (environment; the Mods tab sets the first two through settings.ini):
 *   PS3RECOMP_FSR4_DIR        directory with AMD's DLLs
 *   PS3RECOMP_TU_FSR4_MODEL   "lite": FSR 4 Lite (Linux only; on Windows AMD's DLL picks the model itself
 *                             and nothing reachable from here changes it: the GPU's own is used)
 *   PS3RECOMP_FFXVK_LIB       the bridge library (Linux)
 *   PS3RECOMP_FSR4_COLOR      srgb (default: the game's colour is gamma-encoded
 *                             LDR) | linear
 *   PS3RECOMP_FSR4_AE=1       AMD's automatic exposure
 *   PS3RECOMP_FSR4_CHECK=1    AMD's debug checking (messages on stderr)
 *   PS3RECOMP_FSR4_DCC_STORES_OFF=1  RADV radv_disable_dcc_stores for this run
 *                             (Mesa reads it at instance creation; off by default)
 */
#include "upscale_backend.h"
#include "upscale_internal.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

/* AMD's headers mark the entry points __declspec(dllexport); the entry points
 * here are loaded, not declared for the linker. */
#if !defined(_WIN32) && !defined(__declspec)
#define __declspec(x)
#endif
#include "third_party/ffx_api/api/include/ffx_api.h"
#include "third_party/ffx_api/api/include/ffx_api_types.h"
#include "third_party/ffx_api/api/include/vk/ffx_api_vk.h"
#include "third_party/ffx_api/upscalers/include/ffx_upscale.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#include <limits.h>
#endif

#define VENDOR_AMD 0x1002u

/* ---- the library -------------------------------------------------------------- */
static struct {
    int tried, ok;
    char why[96];
    char dir[1024];
    PfnFfxCreateContext create;
    PfnFfxDestroyContext destroy;
    PfnFfxQuery query;
    PfnFfxDispatch dispatch;
    int (*vk_model)(const char*);        /* Linux bridge only */
    const char* (*vk_error)(void);       /* Linux bridge only */
    uint64_t v4_id;                      /* the 4.x provider's id, 0 not found */
    char v4_name[32];
} L;

static void why(const char* fmt, const char* a = "")
{
    snprintf(L.why, sizeof L.why, fmt, a);
}

static int file_exists(const char* p)
{
    FILE* f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static void exe_dir(char* out, size_t cap)
{
    out[0] = 0;
#ifdef _WIN32
    char b[MAX_PATH];
    const DWORD n = GetModuleFileNameA(nullptr, b, sizeof b);
    if (!n || n >= sizeof b) return;
    b[n] = 0;
    char* s = strrchr(b, '\\');
    if (!s) s = strrchr(b, '/');
    if (s) *s = 0;
    snprintf(out, cap, "%s", b);
#else
    char b[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
    if (n <= 0) return;
    b[n] = 0;
    char* s = strrchr(b, '/');
    if (s) *s = 0;
    snprintf(out, cap, "%s", b);
#endif
}

#ifdef _WIN32
#define SEP "\\"
#define LOADER_DLL "amd_fidelityfx_loader_vk.dll"
#else
#define SEP "/"
#define LOADER_DLL "amd_fidelityfx_loader_vk.dll"
#endif
#define UPSCALER_DLL "amd_fidelityfx_upscaler_vk.dll"

/* Is `dir` one AMD's DLLs are in? */
static int dll_dir_ok(const char* dir)
{
    char p[1100];
    snprintf(p, sizeof p, "%s" SEP LOADER_DLL, dir);
    if (file_exists(p)) return 1;
    snprintf(p, sizeof p, "%s" SEP UPSCALER_DLL, dir);
    return file_exists(p);
}

/* PS3RECOMP_FSR4_DIR, <exe>/fsr4, <exe>, then the repository's work/build-deps
 * (the exe is work/port/build-vk/MyGameRecomp or work/port/build-win/...). */
static int find_dll_dir(void)
{
    char ex[900], c[1100];
    exe_dir(ex, sizeof ex);
    const char* e = getenv("PS3RECOMP_FSR4_DIR");
    if (e && *e) {
        if (dll_dir_ok(e)) { snprintf(L.dir, sizeof L.dir, "%s", e); return 1; }
        why("PS3RECOMP_FSR4_DIR sem as DLLs da AMD (%s)", "");
        return 0;
    }
    static const char* const rel[] = { SEP "fsr4", "", SEP ".." SEP ".." SEP "build-deps" SEP "amd-fsr-sdk-2.4.0",
                                       SEP ".." SEP ".." SEP ".." SEP "build-deps" SEP "amd-fsr-sdk-2.4.0" };
    for (size_t i = 0; ex[0] && i < sizeof rel / sizeof rel[0]; i++) {
        snprintf(c, sizeof c, "%s%s", ex, rel[i]);
        if (dll_dir_ok(c)) { snprintf(L.dir, sizeof L.dir, "%s", c); return 1; }
    }
    why("sem as DLLs da AMD (pasta fsr4/ ou PS3RECOMP_FSR4_DIR)");
    return 0;
}

/* Resolves the library and the ffx* entry points; no Vulkan needed yet. 0 ok. */
static int lib_open(void)
{
    if (L.create) return 0;
    if (!find_dll_dir()) return -1;
#ifdef _WIN32
    char p[1100];
    snprintf(p, sizeof p, "%s\\" LOADER_DLL, L.dir);
    /* The loader finds the upscaler DLL beside itself, now or at the first context. The DLLs they import
     * (the VC++ runtime) are looked for in this folder first, so an app-local copy of msvcp140 /
     * vcruntime140 / vcruntime140_1 in fsr4/ is used and the PC needs no Redistributable. */
    SetDllDirectoryA(L.dir);
    const DWORD ld_flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    HMODULE m = LoadLibraryExA(p, nullptr, ld_flags);
    L.create = (PfnFfxCreateContext)(void*)GetProcAddress(m, "ffxCreateContext");
    L.destroy = (PfnFfxDestroyContext)(void*)GetProcAddress(m, "ffxDestroyContext");
    L.query = (PfnFfxQuery)(void*)GetProcAddress(m, "ffxQuery");
    L.dispatch = (PfnFfxDispatch)(void*)GetProcAddress(m, "ffxDispatch");
#else
    char ex[900];
    exe_dir(ex, sizeof ex);
    char c[1100];
    void* h = nullptr;
    const char* e = getenv("PS3RECOMP_FFXVK_LIB");
    if (e && *e) h = dlopen(e, RTLD_NOW | RTLD_LOCAL);
    static const char* const rel[] = { "/libffx_vk_linux.so", "/lib/libffx_vk_linux.so",
        "/../../build-deps/ffx-vk-linux-src/build/libffx_vk_linux.so",
        "/../../../build-deps/ffx-vk-linux-src/build/libffx_vk_linux.so" };
    for (size_t i = 0; !h && ex[0] && i < sizeof rel / sizeof rel[0]; i++) {
        snprintf(c, sizeof c, "%s%s", ex, rel[i]);
        if (file_exists(c)) h = dlopen(c, RTLD_NOW | RTLD_LOCAL);
    }
    if (!h) h = dlopen("libffx_vk_linux.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) { why("libffx_vk_linux.so não encontrada (PS3RECOMP_FFXVK_LIB)"); return -1; }
    int (*load)(const char*) = (int (*)(const char*))dlsym(h, "ffxvkLoad");
    L.vk_error = (const char* (*)(void))dlsym(h, "ffxvkError");
    L.vk_model = (int (*)(const char*))dlsym(h, "ffxvkFsr4Model");
    L.create = (PfnFfxCreateContext)dlsym(h, "ffxCreateContext");
    L.destroy = (PfnFfxDestroyContext)dlsym(h, "ffxDestroyContext");
    L.query = (PfnFfxQuery)dlsym(h, "ffxQuery");
    L.dispatch = (PfnFfxDispatch)dlsym(h, "ffxDispatch");
    if (!load || !L.create || !L.destroy || !L.query || !L.dispatch) {
        L.create = nullptr;
        why("libffx_vk_linux.so sem as funções do ffx");
        return -1;
    }
    if (load(L.dir) != 0) {
        const char* er = L.vk_error ? L.vk_error() : "?";
        fprintf(stderr, "[upscale] fsr4: ffxvkLoad(%s): %s\n", L.dir, er ? er : "?");
        L.create = nullptr;
        why("a ponte não carregou as DLLs da AMD (veja o log)");
        return -1;
    }
    return 0;
#endif
#ifdef _WIN32
    if (!L.create || !L.destroy || !L.query || !L.dispatch) {
        L.create = nullptr;
        why("a DLL da AMD não exporta o ffx*");
        return -1;
    }
    return 0;
#endif
}

/* Which FSR 4 does the provider list offer on this device? 0 ok (L.v4_id set). */
static int find_provider(const ups_vk_dev* d)
{
    VkDeviceContext dc = { d->device, d->phys, d->gdpa };
    uint64_t count = 0;
    ffxQueryDescGetVersions q;
    memset(&q, 0, sizeof q);
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    q.device = &dc;
    q.outputCount = &count;
    ffxReturnCode_t r = L.query(nullptr, &q.header);
    if (r != FFX_API_RETURN_OK || !count || count > 64) {
        why("a DLL da AMD não listou versões (%s)", "ffxQuery");
        return -1;
    }
    uint64_t ids[64];
    const char* names[64];
    q.versionIds = ids;
    q.versionNames = names;
    r = L.query(nullptr, &q.header);
    if (r != FFX_API_RETURN_OK || count > 64) {
        why("a DLL da AMD não listou versões (%s)", "ffxQuery 2");
        return -1;
    }
    L.v4_id = 0;
    for (uint64_t i = 0; i < count; i++) {
        fprintf(stderr, "[upscale] fsr4: provider %016llx %s\n", (unsigned long long)ids[i], names[i] ? names[i] : "?");
        /* The newest 4.x (names compare as text: "4.1.2" > "4.0.3"). */
        if (names[i] && names[i][0] == '4' && names[i][1] == '.' &&
            (!L.v4_id || strcmp(names[i], L.v4_name) > 0)) {
            L.v4_id = ids[i];
            snprintf(L.v4_name, sizeof L.v4_name, "%s", names[i]);
        }
    }
    if (!L.v4_id) { why("esta GPU/driver não oferece o FSR 4 (só 3.x ou 2.x)"); return -1; }
    return 0;
}

/* ---- the device ---------------------------------------------------------------- */
static VkPhysicalDeviceVulkan11Features s_f11;
static VkPhysicalDeviceVulkan12Features s_f12;
static VkPhysicalDeviceVulkan13Features s_f13;
static VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR s_deriv;
static VkPhysicalDeviceCoherentMemoryFeaturesAMD s_coher;

static void add_ext(const char* e, const char** ext, uint32_t* n, uint32_t cap)
{
    for (uint32_t i = 0; i < *n; i++) if (!strcmp(ext[i], e)) return;
    if (*n < cap) ext[(*n)++] = e;
}

/* Vulkan 1.3 on the instance when the loader has it (the DLL's shaders and
 * calls are 1.3's: float16/int8, integer dot product, subgroup size control,
 * synchronization2), 1.1 at least as for FSR 3.1. */
static void fsr4_instance_setup(uint32_t* api, const char** ext, uint32_t* n, uint32_t cap, PFN_vkGetInstanceProcAddr gipa)
{
    (void)ext; (void)n; (void)cap;
    uint32_t have = VK_API_VERSION_1_0;
    PFN_vkEnumerateInstanceVersion ev = gipa ? (PFN_vkEnumerateInstanceVersion)gipa(VK_NULL_HANDLE, "vkEnumerateInstanceVersion") : nullptr;
    if (ev) ev(&have);
    const uint32_t want = have >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_1;
    if (*api < want) *api = want;
    /* RADV keeps DCC compression off storage images when asked at instance
     * creation: FSR 4's last passes write compressed otherwise. Opt-in, for
     * this process only (docs/UPSCALERS.md has the measurement). */
    const char* e = getenv("PS3RECOMP_FSR4_DCC_STORES_OFF");
    if (e && *e && *e != '0') {
#ifdef _WIN32
        _putenv_s("radv_disable_dcc_stores", "true");
#else
        setenv("radv_disable_dcc_stores", "true", 0);
#endif
    }
}

/* The features the DLL's compute shaders declare, on an AMD GPU that has them
 * all (what the bridge's own probe, tools/ffxquery.cpp, enables): the core
 * shader-capability features, the Vulkan 1.1/1.2/1.3 structs as the device
 * reports them, compute-shader derivatives and AMD coherent memory where
 * offered. Anything else is not touched: a GPU without 1.3 stays as it was. */
static void fsr4_device_features(VkPhysicalDevice phys, VkInstance inst, PFN_vkGetInstanceProcAddr gipa,
                                 const VkPhysicalDeviceFeatures* have, VkPhysicalDeviceFeatures* want,
                                 const char** ext, uint32_t* n, uint32_t cap, void** pnext)
{
    if (!pnext || !phys || !gipa) return;
    PFN_vkGetPhysicalDeviceProperties gp = (PFN_vkGetPhysicalDeviceProperties)gipa(inst, "vkGetPhysicalDeviceProperties");
    PFN_vkGetPhysicalDeviceFeatures2 gf2 = (PFN_vkGetPhysicalDeviceFeatures2)gipa(inst, "vkGetPhysicalDeviceFeatures2");
    PFN_vkEnumerateDeviceExtensionProperties ee = (PFN_vkEnumerateDeviceExtensionProperties)gipa(inst, "vkEnumerateDeviceExtensionProperties");
    if (!gp || !gf2 || !ee) return;
    VkPhysicalDeviceProperties pp;
    gp(phys, &pp);
    if (pp.vendorID != VENDOR_AMD || pp.apiVersion < VK_API_VERSION_1_3) return;
    uint32_t ne = 0;
    ee(phys, nullptr, &ne, nullptr);
    VkExtensionProperties* ep = (VkExtensionProperties*)calloc(ne ? ne : 1, sizeof *ep);
    if (!ep) return;
    ee(phys, nullptr, &ne, ep);
    auto has = [&](const char* name) {
        for (uint32_t i = 0; i < ne; i++) if (!strcmp(ep[i].extensionName, name)) return true;
        return false;
    };
    memset(&s_f11, 0, sizeof s_f11); memset(&s_f12, 0, sizeof s_f12); memset(&s_f13, 0, sizeof s_f13);
    memset(&s_deriv, 0, sizeof s_deriv); memset(&s_coher, 0, sizeof s_coher);
    s_f11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    s_f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    s_f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    s_deriv.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR;
    s_coher.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COHERENT_MEMORY_FEATURES_AMD;
    s_f11.pNext = &s_f12;
    s_f12.pNext = &s_f13;
    void** tail = &s_f13.pNext;
    const int hd = has(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);
    const int hc = has(VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME);
    if (hd) { *tail = &s_deriv; tail = &s_deriv.pNext; }
    if (hc) { *tail = &s_coher; tail = &s_coher.pNext; }
    free(ep);
    VkPhysicalDeviceFeatures2 f2;
    memset(&f2, 0, sizeof f2);
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = &s_f11;
    gf2(phys, &f2);
    /* Costs shader time for nothing here. */
    s_f13.robustImageAccess = VK_FALSE;
    if (hd) add_ext(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME, ext, n, cap);
    if (hc) add_ext(VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME, ext, n, cap);
    want->shaderInt16 = have->shaderInt16;
    want->shaderInt64 = have->shaderInt64;
    want->shaderFloat64 = have->shaderFloat64;
    want->shaderImageGatherExtended = have->shaderImageGatherExtended;
    want->shaderStorageImageMultisample = have->shaderStorageImageMultisample;
    want->shaderResourceMinLod = have->shaderResourceMinLod;
    want->shaderStorageBufferArrayDynamicIndexing = have->shaderStorageBufferArrayDynamicIndexing;
    want->shaderStorageImageArrayDynamicIndexing = have->shaderStorageImageArrayDynamicIndexing;
    want->shaderSampledImageArrayDynamicIndexing = have->shaderSampledImageArrayDynamicIndexing;
    want->shaderUniformBufferArrayDynamicIndexing = have->shaderUniformBufferArrayDynamicIndexing;
    *pnext = &s_f11;
}

/* ---- probe -------------------------------------------------------------------- */
static int fsr4_probe(const ups_vk_dev* d, char* out)
{
    out[0] = 0;
    VkPhysicalDeviceProperties pp;
    PFN_vkGetPhysicalDeviceProperties gp = (PFN_vkGetPhysicalDeviceProperties)d->gipa(d->instance, "vkGetPhysicalDeviceProperties");
    if (!gp) { snprintf(out, 96, "sem vkGetPhysicalDeviceProperties"); return 0; }
    gp(d->phys, &pp);
    if (pp.vendorID != VENDOR_AMD) { snprintf(out, 96, "só em placa AMD"); return 0; }
    if (pp.apiVersion < VK_API_VERSION_1_3) { snprintf(out, 96, "precisa de Vulkan 1.3 no driver"); return 0; }
    /* The full load (the DLLs, a 4.x provider on this GPU) only when FSR 4 is what was asked for:
     * the other methods' start-up does not pay for it; the Mods tab still knows the files are there. */
    if (g_ups_cfg.method != UPS_FSR4) {
        if (!find_dll_dir()) { snprintf(out, 96, "%s", L.why); return 0; }
        return 1;
    }
    if (!L.tried) {
        L.tried = 1;
        L.why[0] = 0;
        L.ok = lib_open() == 0 && find_provider(d) == 0;
        const char* m = getenv("PS3RECOMP_TU_FSR4_MODEL");
        if (L.ok && m && *m && strcmp(m, "auto")) {
            if (!L.vk_model)
                fprintf(stderr, "[upscale] fsr4: model %s: only through the Linux bridge, the GPU's own is used\n", m);
            else if (L.vk_model(m) != 0)
                fprintf(stderr, "[upscale] fsr4: model %s: %s\n", m, L.vk_error ? L.vk_error() : "?");
            else
                fprintf(stderr, "[upscale] fsr4: model %s\n", m);
        }
    }
    if (!L.ok) { snprintf(out, 96, "%s", L.why[0] ? L.why : "indisponível"); return 0; }
    return 1;
}

/* ---- the context --------------------------------------------------------------- */
static struct {
    int want, built;
    ffxContext ctx;
    ups_vk_dev dev;
    uint32_t dw, dh, rw, rh;
    unsigned long frames;
    PFN_vkDeviceWaitIdle wait_idle;
    uint32_t flags;
    int nonlinear;
} C;

static void fsr4_message(uint32_t type, const wchar_t* msg)
{
    char b[256];
    wcstombs(b, msg ? msg : L"", sizeof b - 1);
    b[sizeof b - 1] = 0;
    fprintf(stderr, "[upscale] fsr4 %s: %s\n", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", b);
}

static void fsr4_free(void)
{
    if (C.built) {
        if (C.wait_idle) C.wait_idle(C.dev.device);
        L.destroy(&C.ctx, nullptr);
    }
    C.built = 0;
    C.ctx = nullptr;
}

static int fsr4_build(uint32_t rw, uint32_t rh)
{
    fsr4_free();
    if (!L.ok) return -1;
    VkDeviceContext dc = { C.dev.device, C.dev.phys, C.dev.gdpa };
    ffxCreateContextDescUpscaleVersion ver;
    memset(&ver, 0, sizeof ver);
    ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
    ver.version = FFX_UPSCALER_VERSION;
    ffxOverrideVersion ov;
    memset(&ov, 0, sizeof ov);
    ov.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    ov.header.pNext = &ver.header;
    ov.versionId = L.v4_id;
    ffxCreateBackendVKDesc be;
    memset(&be, 0, sizeof be);
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    be.header.pNext = &ov.header;
    be.deviceContext = dc;
    ffxCreateContextDescUpscale up;
    memset(&up, 0, sizeof up);
    up.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    up.header.pNext = &be.header;
    up.maxRenderSize = { rw, rh };
    up.maxUpscaleSize = { C.dw, C.dh };
    /* FSR 3.1's inputs: plain 0..1 depth (not inverted, finite far), UV vectors at render size
     * with the jitter taken out, no HDR; the colour is the game's gamma-encoded LDR. */
    const char* col = getenv("PS3RECOMP_FSR4_COLOR");
    C.nonlinear = !(col && !strcmp(col, "linear"));
    up.flags = C.nonlinear ? FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE : 0;
    const char* e = getenv("PS3RECOMP_FSR4_AE");
    if (e && *e && *e != '0') up.flags |= FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
    e = getenv("PS3RECOMP_FSR4_CHECK");
    if (e && *e && *e != '0') up.flags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING;
    C.flags = up.flags;
    up.fpMessage = fsr4_message;
    const ffxReturnCode_t r = L.create(&C.ctx, &up.header, nullptr);
    if (r != FFX_API_RETURN_OK) {
        fprintf(stderr, "[upscale] fsr4: context for %ux%u -> %ux%u failed (%u)\n", rw, rh, C.dw, C.dh, (unsigned)r);
        C.ctx = nullptr;
        return -1;
    }
    C.built = 1; C.rw = rw; C.rh = rh;
    /* What it really made: the provider behind the context. */
    ffxQueryGetProviderVersion pv;
    memset(&pv, 0, sizeof pv);
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    const ffxReturnCode_t qr = L.query(&C.ctx, &pv.header);
    fprintf(stderr, "[upscale] fsr4: provider %s (%016llx) context for %ux%u -> %ux%u, %s colour%s\n",
            qr == FFX_API_RETURN_OK && pv.versionName ? pv.versionName : "?", (unsigned long long)pv.versionId,
            rw, rh, C.dw, C.dh, C.nonlinear ? "sRGB" : "linear", (up.flags & FFX_UPSCALE_ENABLE_AUTO_EXPOSURE) ? ", auto exposure" : "");
    if (qr != FFX_API_RETURN_OK || pv.versionId != L.v4_id) {
        fprintf(stderr, "[upscale] fsr4: the context is not the 4.x provider: not used\n");
        fsr4_free();
        return -1;
    }
    return 0;
}

/* The context is made at the first dispatch: its images are sized by the
 * render size, which create() is not told. */
static int fsr4_create(const ups_vk_dev* d, uint32_t dw, uint32_t dh)
{
    fsr4_free();
    if (!L.ok) return -1;
    C.dev = *d; C.dw = dw; C.dh = dh; C.want = 1; C.frames = 0;
    C.wait_idle = (PFN_vkDeviceWaitIdle)d->gdpa(d->device, "vkDeviceWaitIdle");
    return 0;
}

static void fsr4_destroy(void)
{
    fsr4_free();
    C.want = 0;
}

static FfxApiResource fsr4_res(const ups_img& i, int uav, uint32_t state)
{
    if (!i.image) return FfxApiResource{};
    VkImageCreateInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = i.format;
    ci.extent = { i.w, i.h, 1 };
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.usage = uav ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT;
    return ffxApiGetResourceVK((void*)i.image, ffxApiGetImageResourceDescriptionVK(i.image, ci, 0), state);
}

static int fsr4_dispatch(const ups_dispatch* p)
{
    if (C.want && (!C.built || C.rw != p->render_w || C.rh != p->render_h)) {
        if (fsr4_build(p->render_w, p->render_h)) { C.want = 0; return -1; }
    }
    if (!C.built) return -1;
    ffxDispatchDescUpscale dd;
    memset(&dd, 0, sizeof dd);
    dd.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    dd.commandList = (void*)p->cb;
    /* The mod keeps its images in GENERAL: GENERIC_READ is that to the backend, as for FSR 3.1. */
    dd.color = fsr4_res(p->color, 0, FFX_API_RESOURCE_STATE_GENERIC_READ);
    dd.depth = fsr4_res(p->depth, 0, FFX_API_RESOURCE_STATE_GENERIC_READ);
    dd.motionVectors = fsr4_res(p->motion, 0, FFX_API_RESOURCE_STATE_GENERIC_READ);
    dd.reactive = fsr4_res(p->reactive, 0, FFX_API_RESOURCE_STATE_GENERIC_READ);
    dd.output = fsr4_res(p->output, 1, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    dd.jitterOffset = { p->jitter_x, p->jitter_y };
    dd.motionVectorScale = { p->mv_scale_x, p->mv_scale_y };
    dd.renderSize = { p->render_w, p->render_h };
    dd.upscaleSize = { p->output.w, p->output.h };
    dd.enableSharpening = p->sharpness > 0.0f;
    dd.sharpness = p->sharpness;
    dd.frameTimeDelta = p->dt_ms > 0.0f && p->dt_ms < 200.0f ? p->dt_ms : 16.7f;
    dd.preExposure = 1.0f;
    dd.reset = p->reset != 0;
    dd.cameraNear = p->near_z > 0.0f ? p->near_z : 0.1f;
    dd.cameraFar = p->far_z > dd.cameraNear ? p->far_z : 10000.0f;
    dd.cameraFovAngleVertical = p->fov_y > 0.0f ? p->fov_y : 1.0f;
    dd.viewSpaceToMetersFactor = 1.0f;
    dd.flags = C.nonlinear ? FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB : 0;
    const ffxReturnCode_t r = L.dispatch(&C.ctx, &dd.header);
    if (r != FFX_API_RETURN_OK) {
        static int n;
        if (n++ < 8) fprintf(stderr, "[upscale] fsr4: dispatch failed (%u)\n", (unsigned)r);
        return -1;
    }
    C.frames++;
    if (C.frames == 1 || C.frames % 3000u == 0)
        fprintf(stderr, "[upscale] fsr4: %s dispatched %lu frames (%ux%u -> %ux%u)\n", L.v4_name, C.frames,
                p->render_w, p->render_h, p->output.w, p->output.h);
    return 0;
}

extern "C" const ups_backend ups_backend_fsr4 = {
    "FSR 4", fsr4_instance_setup, nullptr, fsr4_probe, fsr4_create, fsr4_dispatch, fsr4_destroy,
    fsr4_device_features,
};
