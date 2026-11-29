/* Force-included ahead of the vendored FSR 2 sources (third_party/fsr2, MIT):
 * what they assume of MSVC, for GCC and Clang (Linux, MinGW, macOS), and the
 * five Vulkan instance functions its backend calls by name, renamed to the
 * mod's own (upscale_fsr2.cpp) -- the port loads Vulkan at run time and links
 * no loader. Nothing in the sources themselves is edited. */
#pragma once
#define FFX_GCC 1
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#ifdef __cplusplus
#include <codecvt>
#include <locale>
#include <string>
template <typename T, size_t N> constexpr size_t ups_countof(T (&)[N]) { return N; }
#define _countof(a) ups_countof(a)
#ifndef __MINGW32__   /* MinGW's secure-CRT header has these (array overloads included) */
template <size_t N> static inline int wcscpy_s(wchar_t (&d)[N], const wchar_t* s)
{
    wcsncpy(d, s, N - 1);
    d[N - 1] = 0;
    return 0;
}
#endif
#endif
#define vkGetPhysicalDeviceProperties        ups_vkGetPhysicalDeviceProperties
#define vkGetPhysicalDeviceProperties2       ups_vkGetPhysicalDeviceProperties2
#define vkGetPhysicalDeviceFeatures2         ups_vkGetPhysicalDeviceFeatures2
#define vkGetPhysicalDeviceMemoryProperties  ups_vkGetPhysicalDeviceMemoryProperties
#define vkEnumerateDeviceExtensionProperties ups_vkEnumerateDeviceExtensionProperties
#define vkGetDeviceProcAddr                  ups_vkGetDeviceProcAddr
