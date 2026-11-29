# Credits

- **[ps3recomp](https://github.com/sp00nznet/ps3recomp)**, by Ned Heller
  (sp00nznet) and its contributors (MIT). This port is ps3recomp plus the
  changes in `work/patches/ps3recomp.patch`. The toolkit snapshot this work
  started from already carried earlier inFAMOUS-specific and Linux work on top
  of upstream; the patch holds all of it.
- **[rpcs3-infamous2](https://github.com/ttmx/rpcs3-infamous2)** by ttmx
  (GPL-2.0). Its reverse engineering of the game's SPU ambient-occlusion and
  lighting jobs (algorithm, record layouts, validation method) is the
  specification the GPU passes here were written from; the passes themselves
  are written anew.
- **[RPCS3](https://rpcs3.net)** (GPL-2.0): the behavioural reference for many
  RSX and lv2 details (cited where they are used), and the tool used to decrypt
  the executable.
- **[FidelityFX FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR)** (AMD,
  MIT) and **[SMAA](https://github.com/iryoku/smaa)** by Jorge Jimenez et al.
  (MIT): the shader sources of the present chain's FSR 1 and SMAA passes,
  kept unmodified with their licences in the toolkit patch
  (`libs/video/vulkan/fsr1/`, `libs/video/vulkan/smaa/`).
- **[ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux)** (MIT, DuIslingr) and **AMD
  FidelityFX FSR SDK 2.4** (AMD, MIT): FSR 4 (`mods/upscale/upscale_fsr4.cpp`). The SDK's public API
  headers are kept unmodified with AMD's notice in `work/port/mods/upscale/third_party/ffx_api/`; AMD's
  signed DLLs (`amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll`, listed as MIT in the
  SDK's `license.md`) and, on Linux, the ffx-vk-linux bridge that runs them in-process are loaded at run
  time from files the user supplies; none of them is in the repository.
- **[Dear ImGui](https://github.com/ocornut/imgui)** (MIT): the launcher and the
  in-game menu. `scripts/setup.sh` fetches it at a fixed tag.
- **[SamiEnazi/infamous2-port](https://github.com/SamiEnazi/infamous2-port)**
  (MIT, Copyright (c) 2026 Sami Enazi): the PS3 NaN rules (SAT, MIN/MAX,
  SEQ/SNE, POW) and `RSX_FP_OWNPX` (a texel read at the fragment's own pixel)
  of their fix for the black spots on faces in cutscenes on AMD GPUs, v0.5.5 and
  v0.5.6 (commits `edf88ee`, `59301c2`), adapted in
  `libs/video/rsx_fp_decompiler.c` (patch `work/patches/ps3recomp.patch`).
  Their one-click Setup (v0.6.x: pick the game's folder, `.iso` or `.pkg`,
  fetch what is missing, build, play) was also the reference for the *flow* of
  `tools/setup/`; that code is written anew (C++ with SDL2 and Dear ImGui, no
  line of their PowerShell, C# or Python is copied).
  Their licence:

```
MIT License

Copyright (c) 2026 Sami Enazi

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

- **inFAMOUS Mod Manager** by **tiffsomniac** (0.2): the format of the community's
  mods (`mod.json`, `modular.json`, whole `.xpps` files, `texture_patches/` and
  `xpps_patches/`). The port reads the format; it does not use the Manager's
  code.
- **[SamiEnazi/infamous2-port](https://github.com/SamiEnazi/infamous2-port)**
  (MIT, Copyright (c) 2026 Sami Enazi), again, for reading that format: the
  PSARC reader, hiding a file from an archive's TOC so the game falls back to
  the loose copy, the texture-patch and packed-file-patch name rules, the DXT
  flip, the texture finder that refuses a patch made for another version of a
  file, the packed-file replacement that fixes up the later offsets, the
  `modular.json` options and default picks, and the zip checks (entry names,
  programs, sizes, CRC, install through a hidden folder). Adapted in
  `runtime/ppu/ppu_fs_modfmt.h` (patch `work/patches/ps3recomp.patch`) and in
  `work/port/modfmt.cpp`, `work/port/modfmt_ui.cpp`, each adapted spot marked
  in a comment. Their licence is the one above.
- Written with AI assistance (Claude).
