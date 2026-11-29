# Modding SDK: make creating mods easy

Goal: a community member can CREATE mods for the inFAMOUS 2 PC port (not only install them): one folder with
textures, shaders, data patches and files; conflicts reported; one CLI for new/validate/pack; a creator guide.

## Findings (read before designing)

| Fact | Where | Consequence |
|---|---|---|
| Texture packs are read from ONE folder, `PS3RECOMP_TEXPACK_DIR` (`user/texpack/`), by `<16 hex>*.png\|.dds` (exact-case ext). A BC7 DX10 `.dds` wins over a `.png` of the same name. | toolkit `libs/video/rsx_remaster_texpack.c` | loader had to learn a `|`-separated list of folders, first wins (API below). |
| Shader mods already take several folders (`PS3RECOMP_SHADER_MODS`, `\|`, first wins), max 4. | toolkit `libs/video/rsx_remaster_shader.c` | only the cap changes (4 -> 32). The remaster mod's own folder is last in the list. |
| The remaster mod sets both env vars from its options; `port_settings_put` never overwrites a set variable. | `work/port/mods/remaster/remaster_mod.cpp`, `settings.cpp` | mod folders are composed in `modfmt::export_env` (runs right after `port_settings_export`), by overwriting the variable; no edit to either file. |
| `mod.json` mods are skipped by `PS3_MODS` (the whole-file overlay in settings.cpp): a Manager-format mod cannot carry loose files (`movies/*.bik`), and zips need a `mod.json`. | `settings.cpp` | `export_env` recomposes `PS3_MODS` in load order and adds `mod.json` mods that have a `files/` and no `modular.json`. Zips of file mods now install. |
| The guest's memory is flat (`vm_base + addr`, big-endian bytes). A port thread already pokes it (skipcut mod, one thread, `vm_base`). | `mods/skipcut/skipcut_mod.cpp` | the patch applier needs no hook in the PPU code: a port thread writes through `vm_base`. The one wiring needed is a call right after `ppu_load_elf` in `main.cpp`. |
| Game code is lifted ahead of time: `EBOOT.elf` text is dead data at run time. The ELF has one R E `PT_LOAD` (0x10000-0x8C96E8) that holds code AND read-only data (lifted functions stop at 0x6EB250; none start in 0x6EB250-0x7A3B84; strings and constants live there) and one RW `PT_LOAD` (0x8D0000-0xB2DF88). Sections are stripped. | `readelf -l work/EBOOT.elf`, function list of `work/src/recomp` | refuse writes in any `PF_X` segment, with an explicit per-patch `rodata = yes` for constants inside that segment (the port cannot tell code from rodata there, so the author says it). |
| `mods/` of the user is not in the repo; the zip install whitelists extensions (`json xpps xpp dds bin png jpg jpeg txt md`). | `modfmt.cpp` | whitelist gets `ini hlsl patch bik`; programs stay refused. |
| Manager patch names have regexes only in the toolkit header (`parse_tex_name`, `parse_xp_name`). | `runtime/ppu/ppu_fs_modfmt.h` | ported to `modfmt.cpp` and `modkit.py`; parity-tested on a name corpus against the C++ (`tests/modkit_parity.cpp`). |

## Design

```
mods/<mod>/
  mod.json | mod.ini     identity (mod.json = zip-installable)
  modular.json           optional options; an option's folder may carry textures/ and shaders/
  textures/              <16 hex>[_..].png|.dds   (same rules as user/texpack)
  shaders/               vs_|ps_<16 hex>.hlsl|.patch (same rules as user/shaders)
  patches/*.ini          data patches (new)
  files/                 loose USRDIR files; Manager xpps / texture_patches / xpps_patches
```

* Order: the mods tab's order (`[mods] enabled`). Last wins. Texture/shader folders are handed to the loaders
  in reverse load order so "first wins" means "last mod wins". The player's `user/texpack` and `user/shaders`
  stay first (they win over every mod). Shader mod folders go in front of the remaster's own folder.
* Texture loader API (toolkit): `PS3RECOMP_TEXPACK_DIR=<dir>[|<dir>...]`, up to 32 folders, first folder that has a
  name wins; inside one folder a `.dds` beats a `.png`. A slot keeps the full path of its file. Log:
  `[texpack] N replacement(s) in <dir> (M already taken by an earlier folder)`.
* Patch format (INI-like, no dependency): `[id]` section = one patch; keys `name description author default
  apply rodata game`; writes `be8|be16|be32|be64|bef32|bef64|bytes 0xADDR = value`; guards
  `expect <type> 0xADDR = value` (all must hold before the first write; a failed guard writes nothing).
  `apply = load` (once, after the ELF is in memory, before any guest code), `after <ms>` (once), `frame`
  (every ~16 ms). A problem anywhere in a patch refuses the whole patch (fail closed). Only main memory
  0x10000-0x0FFFFFFF; PF_X segments refused unless `rodata = yes`. Per-patch toggles in the Mods tab, saved as
  `[mod.patches.<mod>] <id> = 0|1`.
* Conflicts (`modfmt::conflicts`): same whole file / loose file / texture hash / shader hash / Manager texture
  offset / overlapping xpps byte range / overlapping patch bytes between enabled mods, each naming the mods and the
  winner; shown in the Mods tab and logged `[mods] clash: ...`.
* `work/tools/modkit.py`: `new`, `validate` (mod.json, modular.json, names, PNG/BC7 DDS headers, shader patch blocks,
  patch syntax and segment rule, program files, zip limits, clashes with the other mods), `pack` (reproducible
  zip), `dump-help`.
* Docs: `docs/MODDING.md` (pt-BR + English), links from README and MODS.md.

## Not doing

* Live toggling of patches in game (restart, like every mod option); restoring original bytes.
* Code patches (the code is not interpreted); a texture-variant API beyond the loader above.
* Patches inside an option's folder (they live in the mod's own `patches/`).

## Acceptance

Unit tests for every parser and rule (modfmt_test, modpatch_test, modkit_test with C++ parity); one Linux game start
with a mod carrying textures + a patch whose log lines prove it (`work/tests/modsdk_game.sh`).
