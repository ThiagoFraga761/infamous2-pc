/* FSR 4 (AMD's ML upscaler) as a method the settings can name and the UI can
 * explain -- it does not run in this port. docs/UPSCALERS.md "FSR 4" has the
 * GO/NO-GO with sources; in short:
 *   - AMD ships FSR 4 (4.1.2 in FSR SDK 2.4) only as signed Windows DLLs
 *     (amd_fidelityfx_upscaler_vk.dll / _dx12.dll) under a binary-only
 *     licence that forbids reverse engineering, and the Vulkan path needs
 *     AMD's own Windows driver (Adrenalin 26.10.1 or later);
 *   - on Linux, FSR 4 runs today only for DX12 games under Proton
 *     (vkd3d-proton 3.0 translates AMD's WMMA shaders to
 *     VK_KHR_cooperative_matrix + VK_EXT_shader_float8 on RADV), with the
 *     DLL from the game or from Proton;
 *   - there is no Linux library a native Vulkan program could load the way
 *     DLSS loads NGX, so the probe says so and the mod falls back to FSR 3.1.
 * Nothing of AMD's is in the repository or loaded from here. */
#include "upscale_backend.h"

#include <stdio.h>

/* The fallback is FSR 3.1, whose passes want Vulkan 1.1 on the instance. */
static void fsr4_instance_setup(uint32_t* api, const char** ext, uint32_t* n, uint32_t cap, PFN_vkGetInstanceProcAddr gipa)
{
    (void)ext; (void)n; (void)cap; (void)gipa;
    if (*api < VK_API_VERSION_1_1) *api = VK_API_VERSION_1_1;
}

static int fsr4_probe(const ups_vk_dev* d, char* why)
{
    (void)d;
#ifdef _WIN32
    snprintf(why, 96, "não ligado nesta versão (precisa do FSR SDK 2.4 e do driver AMD do Windows)");
#else
    snprintf(why, 96, "a AMD não publica FSR 4 para Linux nativo; só via Proton");
#endif
    return 0;
}

static int fsr4_create(const ups_vk_dev* d, uint32_t w, uint32_t h)
{
    (void)d; (void)w; (void)h;
    return -1;
}

static int fsr4_dispatch(const ups_dispatch* p)
{
    (void)p;
    return -1;
}

static void fsr4_destroy(void) {}

const ups_backend ups_backend_fsr4 = {
    "FSR 4", fsr4_instance_setup, NULL, fsr4_probe, fsr4_create, fsr4_dispatch, fsr4_destroy,
};
