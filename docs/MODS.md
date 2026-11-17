# Mods

The port loads player mods from the `mods/` folder next to `disc/` (or the folder
in `PS3_MODS_DIR`). Turn them on or off in the **Mods** tab of the launcher or of
the in-game menu (F1). They take effect the next time the game opens.

Two kinds of folder live in `mods/`: the older whole-file overlay below, and
the community's Mod Manager format ([further down](#community-mods-the-infamous-mod-managers-format)),
recognised by a `mod.json`.

## Layout

```
mods/
  my-mod/
    mod.ini          optional
    files/           mirrors the game's PS3_GAME/USRDIR
      movies/...
      ui/...
      cache/psarc/...
```

`mod.ini` (all keys optional; without it the folder name is shown):

```ini
name = Better Intro
author = you
version = 1.0
description = Replaces the opening video.
```

## How files are replaced

When the game opens a file under its `USRDIR/` (the disc's, or the installed copy
under `hdd0/game/<id>/USRDIR`), the port looks for the same
relative path under `files/` of every enabled mod. The last enabled mod in the
list wins, and the disc's file is used when no mod has it. The log says which
files came from a mod (`[fs] mod file: ...`).

A folder with only `files/` replaces whole files; loose files such as the Bink
videos in `movies/` can be replaced one by one. What lives inside the
`.psarc` archives (most of the game's data) is changed by the Mod Manager's
format instead: texture and packed-file patches, below.

## Built-in mods

Besides the folders under `mods/`, some features that are not the PS3's are
built into the port as mods of their own: they live in their own sources, a
CMake option leaves them out of the build, and a switch in `user/settings.ini`
turns them off at run time. With every built-in mod off (or not built), the
port draws and plays what the PS3 did.

```ini
[mods]                ; the switches: name = 0|1
remaster = 1

[mod.remaster]        ; each mod's own keys, in a section named after it
shadow_scale = 2
```

The base port keeps `[mods]` switches and `[mod.<name>]` sections it does not
know as text and writes them back, so a build without a mod does not lose that
mod's settings (`port_mod_opt`, `port_mod_opt_set` in `port/settings.h`).

| Mod | CMake option | Switch | What it is |
|---|---|---|---|
| Co-op | `INFAMOUS_COOP` (off) | `[mods] coop_characters` for the skins and allies | docs/coop/ |
| Remaster | `INFAMOUS_MOD_REMASTER` (on) | `[mods] remaster` (1 when absent) | docs/REMASTER.md |
| Temporal upscaler | `INFAMOUS_MOD_UPSCALE` (off) | `[mods] upscale` (0 when absent) | docs/UPSCALERS.md |

### Remaster

The picture beyond the PS3: shadow map and water reflection at a higher
resolution, a wider shadow filter, 16x anisotropic filtering, full-resolution
particles, a longer draw distance, texture packs and shader patches. Its
options are in the **Mods** tab (in the launcher and in the F1 menu) and under
`[mod.remaster]`; the keys, what each costs and the A/B screenshots are in
docs/REMASTER.md. Full-resolution particles and the anisotropic filter used to
be base options (`[mods] fullres_particles`, `aniso`); the mod takes those old
values until its own keys are written.

**Texture packs.** With *Exportar texturas* on, every texture the game shows
is written once to `user/texdump/` as `<16 hex>_<w>x<h>.png`. Upscale or edit
them with your own tools and put the results in `user/texpack/` with the same
name (any size; a suffix after the 16 hex digits is fine), then turn *Pacote de
texturas* on. The folder is yours: the port never ships game textures.

**Shader patches.** With *Exportar shaders* on, every shader the game builds
is written to `user/shader_dump/` as `vs_<hash>.hlsl` / `ps_<hash>.hlsl`. A
file of the same name in `user/shaders/` replaces it (`.hlsl`, the whole text)
or edits it (`.patch`, `@@ find` / `@@ replace` / `@@ end` blocks). The mod's
own patches are in `work/port/mods/remaster/shaders/`; a file in `user/shaders/`
wins over them. F7 rebuilds the shaders whose files changed, in game.

### Temporal upscaler

Motion vectors, projection jitter and a temporal upscaler (AMD FSR 2.2; NVIDIA
DLSS and Intel XeSS with the player's own SDKs) in the present chain:
docs/UPSCALERS.md. CMake `INFAMOUS_MOD_UPSCALE` (off), switch `[mods] upscale`
(0 when absent), options under `[mod.upscale]` (`method`, `quality`,
`sharpness`, `mv_debug`, `jitter`). Off, no hook is installed: no jitter, and
the present chain is the base port's (FSR 1, SMAA...). The renderer's hook
points are in the toolkit (`libs/video/rsx_upscale_hooks.h`); the mod's sources
are `work/port/mods/upscale/`.

## Community mods: the inFAMOUS Mod Manager's format

The **Mods** tab (launcher and F1) lists, in this order: the port's own mods
(below), then the mods of the `mods/` folder. The format is tiffsomniac's
**inFAMOUS Mod Manager** (0.2): mods made for it work as they are, without the
Manager or its Unlocker, and the game's files are never changed. The way this
port reads the format is adapted from
[SamiEnazi/infamous2-port](https://github.com/SamiEnazi/infamous2-port) (MIT,
Copyright (c) 2026 Sami Enazi), which reads the same format; every adapted
spot says so in a comment (`runtime/ppu/ppu_fs_modfmt.h` in the toolkit patch,
`work/port/modfmt.cpp`, `modfmt_ui.cpp`). See the credits in the README and
CREDITS.md.

```
<mod>/mod.json        {"game": "inf2", "name", "author", "version", "description"}
<mod>/files/          whole .xpps/.xpp files that replace the game's, by file name, any subfolder
                      (a mod with no files/ keeps them in the mod folder itself)
<files>/texture_patches/<target>.xpps/data<OFFSET>_..._<W>x<H>_<DXTn>_m<mips>.dds
                      a texture written into the target, OFFSET bytes past its data start
                      (the big-endian u32 at +40), the DDS rows flipped back
<files>/xpps_patches/<target>.xpps/file_<i>_<abs>.bin
                      packed file i of the target replaced whole: its size, the later files'
                      offsets, its chunk's size, the later chunks' offsets and the data size are fixed
<files>/xpps_patches/<target>.xpps/file_<i>_<abs>_offset_<o>.bin
                      these bytes written at offset o inside packed file i
<mod>/modular.json    {"modules": [{"id", "name", "paths": [...]}],
                       "groups": [{"id", "name", "type": "toggle"|"dropdown",
                                   "options": [{"id", "name", "paths": [...]}]}]}
                      the chosen options' paths (folders of the mod) are the parts that apply
```

The xpps patches are patches of the **data inside the game's own `.xpps`
packs** (the `PACK` files that live inside the `.psarc` archives): they are
never PS3 memory patches or code. A mod with a `mod.json` goes through this
path; a folder with only `files/` (and an optional `mod.ini`) is the port's
older whole-file overlay, unchanged.

**How it is applied** (`runtime/ppu/ppu_fs_modfmt.h`, in the toolkit). The game
reads a file out of its `.psarc` archives when one holds it, and the loose file
under `USRDIR` when none does. Every game file a mod changes is hidden from the
archives: when the game opens an archive, the TOC record of that name gets an
MD5 one larger *in the read buffer* (never on disk, for `cellFsRead` and the
AIO read alike), and the game then asks for the loose file. That open or stat is
answered with the mod's own file, or with a build of the original (read out of
the highest archive that has it: patchN, infamous2, infamous1) with the patches
written in, made once into `user/modcache/`. The log says what happened
(`[modfmt] built ...`, `... file(s) hidden ...`, `[fs] mod file: ...`). The port
(`modfmt.cpp`) decides which mods and options are on and in what order, and
hands the layer only the folders to apply (`PS3_MODFMT_ROOTS`, `|`-separated;
`PS3_MODFMT_CACHE`).

Checks (each refuses the file and leaves the game's own, said in the log): a
texture is written only where this game's copy of the file has a texture of
exactly that size, format and mip count (a mod made from another version of the
file, say the US digital release's `cole_gold_amp.xpps`, is refused rather than
written beside the texture); every patch is bounds-checked; a packed-file
replacement that would overwrite the file's own tables is refused; a mod file
over 512 MB is refused; links inside a mod folder are ignored.

**Order.** Mods apply in the order of `[mods] enabled` (the list in the tab;
**Subir**/**Descer** move a mod). When two change the same thing, the one lower
in the list wins: the same whole file, or the same texture offset. This is
simpler than the Manager's own rule, which refuses to turn on a clashing mod;
here both load and the later one wins. Packed-file patches apply in file-index
order.

**Options.** `modular.json` modules and toggle groups are check boxes; a
dropdown group is one at a time (radio buttons). With nothing saved, every
toggle is on and each dropdown has its first option, as in the Manager. The
choice is saved as `pick = id,id` under `[mod.pack.<folder>]` in
`user/settings.ini` (`-` = no toggle on). A mod that has options applies only the
folders its chosen options name (inside the mod, never `..`); one without applies
`files/`.

**Add a mod from a zip** (Mods > Mods da comunidade). Type a path (`~/` works),
or **Procurar zips** lists the `.zip` files of `~/Downloads` and of `mods/`,
newest first, each already checked (a zip with no `mod.json` is only counted).
**Instalar** extracts it into `mods/<name>/`; a name already there offers
**Substituir**, which keeps the old folder until the new one is in place. The
zip is checked whole before anything is written:

- every entry name stays inside the mod's folder: no absolute path, `..`, drive
  letter, `:` stream, device name (`CON`, `NUL`, `COM1`...), name ending in a dot
  or space, or character outside plain ASCII; `\` is read as `/`; no two
  entries are the same file (zip-slip);
- a zip with a program anywhere in it (`exe`, `dll`, `bat`, `cmd`, `ps1`, `vbs`,
  `js`, `msi`, `lnk`, `py`, `jar`, `sh`, `so`...) is refused whole;
- at most 20,000 entries, 512 MB per file and 2 GB in all; ZIP64, split and
  password-protected zips, and compression other than stored or deflate, are
  refused;
- exactly one `mod.json`, at the top or one folder down, that names inFAMOUS 2
  (`"game": "inf2"`); inFAMOUS 1 and Festival of Blood mods are refused;
- only mod files are taken out (`json`, `xpps`, `xpp`, `dds`, `bin`, `png`,
  `jpg`, `jpeg`, `txt`, `md`); the rest is left out and counted;
- every file's CRC is checked as it is unpacked; the mod goes into a hidden
  `.installing-*` folder inside `mods/` and is renamed into place at the end, so
  a failed install leaves nothing behind.

A new mod is turned on, with its default options. **Desinstalar** (two clicks)
removes the folder `mods/<name>/` (only a real folder directly inside `mods/`).
Everything here takes effect the next time the game opens; the tab's footer says
so ("Reinicie o jogo para aplicar: mods").

## The port's own mods in the tab

The top of the Mods tab has one header per built-in mod, with its state in the
title (`ligado`, `desligado`, `fora do build`) and its main options inside, read
from and saved to `user/settings.ini`:

| Header | Switch | Options in the tab | Takes effect |
|---|---|---|---|
| Co-op: split screen and online | `[mods] coop` (1 when absent) | `[coop] split`, `icon`, `quality` | the switch and the icon at once; split when a host starts |
| Co-op: characters and skins | `[mods] coop_characters` | `[coop] p2_char`, `p2_skin`, `p1_skin`, `p2_powers` | the next start |
| Temporal upscaler | `[mods] upscale` | `[mod.upscale] method`, `quality` and the rest | the next start |
| Remaster | `[mods] remaster` | the keys of `[mod.remaster]` | the next start |

`[mods] coop = 0` hides what leads to the co-op mod (the start screen's JOGAR
ONLINE, the F1 Online tab, the Wi-Fi icon and panel) while no session runs. A mod
that is not in the build shows "fora do build" with how to build it: co-op and
characters need `-DINFAMOUS_COOP=ON` (`scripts/build.sh --coop`), the upscaler
`-DINFAMOUS_MOD_UPSCALE=ON`, the remaster `-DINFAMOUS_MOD_REMASTER=ON`.

## Tests

- `work/port/tests/modfmt_test.cpp`: mod.json and modular.json, default and saved
  picks, the folders applied, every zip refusal on crafted zips, install,
  replace and uninstall, the environment handed to the file layer. Build and run:
  `c++ -std=c++17 -I work/port work/port/modfmt.cpp work/port/settings.cpp work/port/tests/modfmt_test.cpp -lz -o /tmp/mt && /tmp/mt`
  (also `modfmt_test` in `work/port/liftless/`).
- `runtime/ppu/tests/test_modfmt.cpp` (toolkit): the name rules, a synthetic
  `PACK` file with a texture patch, a chunk patch and a packed-file replacement,
  the refusal of a texture made for another version, and the TOC hiding of a
  synthetic PSARC. `c++ -std=c++20 -I runtime test_modfmt.cpp -lz`.
- `work/tests/modfmt_game.sh [shot]`: one game start with a mod made from the
  game's own Cole file (kept in `/tmp`, never committed), checking the build, the
  hidden TOC entry and the served file in the log.

## Not yet

- A clash between two mods is not refused as the Manager does: the later wins.
- Per-option preview pictures and the Manager's "Unlocker" are not part of this.
- Code patches: the game's code is recompiled ahead of time, so patches to its
  machine code do not apply; data patches would need their own mechanism.
