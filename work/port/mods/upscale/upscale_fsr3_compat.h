/* Force-included ahead of the vendored FidelityFX SDK 1.1.4 sources
 * (third_party/ffx_sdk, MIT): what they assume of MSVC, for GCC and Clang,
 * and the Vulkan functions its backend calls by name, renamed to the mod's
 * own (upscale_fsr3.cpp) -- the port loads Vulkan at run time and links no
 * loader. Nothing in the sources themselves is edited. The SDK's functions
 * that share a name with FSR 2.2.1's (third_party/fsr2, linked into the same
 * binary) are renamed here too. */
#pragma once
#define FFX_GCC 1
#define FFX_FSR3UPSCALER 1
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#ifdef __cplusplus
#include <cmath>
#endif
#ifdef __cplusplus
#include <codecvt>
#include <locale>
#include <string>
template <typename T, size_t N> constexpr size_t ups3_countof(T (&)[N]) { return N; }
#define _countof(a) ups3_countof(a)
#ifndef __MINGW32__   /* MinGW's secure-CRT header has wcscpy_s/strcpy_s, array overloads included */
static inline int wcscpy_s(wchar_t* d, size_t n, const wchar_t* s)
{
    if (!n) return 1;
    wcsncpy(d, s, n - 1);
    d[n - 1] = 0;
    return 0;
}
template <size_t N> static inline int wcscpy_s(wchar_t (&d)[N], const wchar_t* s) { return wcscpy_s(d, N, s); }
static inline int strcpy_s(char* d, size_t n, const char* s)
{
    if (!n) return 1;
    strncpy(d, s, n - 1);
    d[n - 1] = 0;
    return 0;
}
template <size_t N> static inline int strcpy_s(char (&d)[N], const char* s) { return strcpy_s(d, N, s); }
#endif
#endif
/* The Vulkan backend marks its per-effect context alignas(32) but carves the
 * array out of the caller's scratch buffer at 4-byte alignment (MSVC never
 * emits aligned vector stores for it; GCC at -O2 does, and faults). Dropping
 * the alignment keeps the size and the layout consistent inside these TUs. */
#define alignas(x)
#define vkGetPhysicalDeviceProperties        ups3_vkGetPhysicalDeviceProperties
#define vkGetPhysicalDeviceProperties2       ups3_vkGetPhysicalDeviceProperties2
#define vkGetPhysicalDeviceFeatures          ups3_vkGetPhysicalDeviceFeatures
#define vkGetPhysicalDeviceFeatures2         ups3_vkGetPhysicalDeviceFeatures2
#define vkGetPhysicalDeviceMemoryProperties  ups3_vkGetPhysicalDeviceMemoryProperties
#define vkEnumerateDeviceExtensionProperties ups3_vkEnumerateDeviceExtensionProperties
#define vkCreateBuffer                       ups3_vkCreateBuffer
#define sprintf_s snprintf
#define FFX_UNUSED(x) ((void)(x))
/* The SDK sizes its opaque contexts for a 2-byte wchar_t (Windows); the
 * private ones hold resource names, and with GCC's 4-byte wchar_t they
 * outgrow it (ffx_fsr3upscaler.cpp's static_assert). The size macro is
 * read where it is used, so redefining it after ffx_types.h is enough. */
#ifdef __cplusplus
#include <FidelityFX/host/ffx_types.h>
#undef FFX_SDK_DEFAULT_CONTEXT_SIZE
#define FFX_SDK_DEFAULT_CONTEXT_SIZE (1024 * 256)
#endif
/* Functions FSR 2.2.1's backend (third_party/fsr2) defines under the same
 * name, with its own BackendContext_VK: one binary, so the SDK's get the
 * mod's prefix (the names the SDK's own header declares included). */
#define ffxGetCommandListVK                      ups3_ffxGetCommandListVK
#define ffxGetDeviceVK                           ups3_ffxGetDeviceVK
#define addBarrier                               ups3_addBarrier
#define flushBarriers                            ups3_flushBarriers
#define findMemoryTypeIndex                      ups3_findMemoryTypeIndex
#define getVKAccessFlagsFromResourceState        ups3_getVKAccessFlagsFromResourceState
#define getVKImageLayoutFromResourceState        ups3_getVKImageLayoutFromResourceState
#define getVKImageUsageFlagsFromResourceUsage    ups3_getVKImageUsageFlagsFromResourceUsage
#define getVKPipelineStageFlagsFromResourceState ups3_getVKPipelineStageFlagsFromResourceState
#define setVKObjectName                          ups3_setVKObjectName
#define vkGetDeviceProcAddr                      ups3_vkGetDeviceProcAddr
