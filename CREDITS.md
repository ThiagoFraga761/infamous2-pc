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
- **[Dear ImGui](https://github.com/ocornut/imgui)** (MIT): the launcher and the
  in-game menu. `scripts/setup.sh` fetches it at a fixed tag.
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
