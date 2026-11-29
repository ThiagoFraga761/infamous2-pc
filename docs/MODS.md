# Mods

The port loads player mods from the `mods/` folder next to `disc/` (or the folder
in `PS3_MODS_DIR`). Turn them on or off in the **Mods** tab of the launcher or of
the in-game menu (F1). They take effect the next time the game opens.

**Making mods** (textures, shaders, data patches, packaging with `work/tools/modkit.py`): [MODDING.md](MODDING.md).
A mod folder can also carry `textures/`, `shaders/` and `patches/` next to `files/`; they are switched on and ordered
with the mod, and the tab reports clashes between enabled mods.

Two kinds of folder live in `mods/`: the older whole-file overlay below, and
the community's Mod Manager format ([further down](#community-mods-the-infamous-mod-managers-format)),
recognised by a `mod.json`.

## Layout

```text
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
| Skip cutscenes | `INFAMOUS_MOD_SKIPCUT` (on) | `[mods] skipcut` (1 when absent) | [below](#skip-cutscenes) |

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

### Skip cutscenes

Skips the game's videos and cutscenes through the game's own ways of ending
them, so the scripts go on as after watching to the end
(rpi/skip-cutscenes/REQUEST.md has the investigation):

- **Videos** (the comic-style Bink videos, `movies/cutscene/v_*.bik`): hold
  START (pad Start/Options, keyboard Enter) for a second. A hint with a
  progress bar sits in the bottom right corner while a video plays. The mod
  asks the game's movie player to abort, which leaves through the same exit
  as the end of the file. The game lets a video end this way only after its
  first 2.8 s.
- **Real-time cutscenes** (drawn by the engine, such as the pier after a new
  game): START opens the pause menu, then **PULAR VÍDEO**. That entry is the
  game's own. The game hides it through the prologue of a new game; the mod
  keeps it on everywhere.
- **Boot logo video** (`splash_*.bik`): not played. The file layer reports it
  as missing (`PS3RECOMP_TEST_SKIP_MOVIES=splash_`), and the game goes on
  without it.

```ini
[mods]
skipcut = 1           ; the switch (takes effect at once from the Mods tab)

[mod.skipcut]
pause_entry = 1       ; "Pular vídeo" in the pause menu of every cutscene (at once)
hold_videos = 1       ; hold START to end a video (at once)
hold_ms = 1000        ; how long, 300-3000 (at once)
boot_logos = 1        ; no boot logo video (next start)
```

The "cutscenes may be skipped" switch is a byte in the player data the game
saves (`0xA008A3`). A save made with the mod on keeps it set, as every save
made after the prologue already does, so the pause entry stays there in that
save even with the mod off. Off, the mod writes nothing to the game's memory.
The mod's sources are `work/port/mods/skipcut/`; it builds on Linux and
Windows (one worker thread, no platform calls).

*Pular cutscenes (pt-BR):* segure START (Start/Options no controle, Enter no
teclado) por 1 s para pular um vídeo; numa cutscene em tempo real, START e
**PULAR VÍDEO** no menu de pausa do próprio jogo, que o mod deixa disponível
também no prólogo. O vídeo de logos da abertura não toca. Tudo isso fica na
aba Mods (launcher e F1) e em `[mod.skipcut]`.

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

Every card has a cover on its left. A community mod's is the first of
`cover.png`, `preview.png`, `thumbnail.png`, `icon.png` in its folder; a
built-in mod's is `user/covers/<id>.png` (`coop`, `chars`, `upscale`,
`remaster`, `skipcut`), a print of your own if you like. Any size: it is
cropped to 16:9. Without one, the card draws a cover in the mod's colour with
its initials. The pictures are read once per start, up to 16
(`work/port/ui_covers.h`): a mod installed while the game runs shows the drawn
cover until the next start.

The top of the Mods tab has one header per built-in mod, with its state in the
title (`ligado`, `desligado`, `fora do build`) and its main options inside, read
from and saved to `user/settings.ini`:

| Header | Switch | Options in the tab | Takes effect |
|---|---|---|---|
| Co-op: split screen and online | `[mods] coop` (1 when absent) | `[coop] split`, `icon`, `quality` | the switch and the icon at once; split when a host starts |
| Co-op: characters and skins | `[mods] coop_characters` | `[coop] p2_char`, `p2_skin`, `p1_skin`, `p2_powers` | the next start |
| Temporal upscaler | `[mods] upscale` | `[mod.upscale] method`, `quality` and the rest | the next start |
| Remaster | `[mods] remaster` | the keys of `[mod.remaster]` | the next start |
| Pular cutscenes | `[mods] skipcut` | `[mod.skipcut] pause_entry`, `hold_videos`, `hold_ms`, `boot_logos` | at once; `boot_logos` the next start |

`[mods] coop = 0` hides what leads to the co-op mod (the start screen's JOGAR
ONLINE, the F1 Online tab, the Wi-Fi icon and panel) while no session runs. A mod
that is not in the build shows "fora do build" with how to build it: co-op and
characters need `-DINFAMOUS_COOP=ON` (`scripts/build.sh --coop`), the upscaler
`-DINFAMOUS_MOD_UPSCALE=ON`, the remaster `-DINFAMOUS_MOD_REMASTER=ON`, the skip-cutscenes mod
`-DINFAMOUS_MOD_SKIPCUT=ON`.

## Creator kit

One folder carries everything (docs/MODDING.md has the guide):

| Folder | What | Loader | Order |
|---|---|---|---|
| `textures/` | `<16 hex>[_..].png\|.dds` replaces a texture by hash | toolkit `rsx_remaster_texpack.c`, `PS3RECOMP_TEXPACK_DIR=<dir>\|<dir>...` (up to 32, first wins) | `user/texpack`, then enabled mods last to first |
| `shaders/` | `vs_\|ps_<16 hex>.hlsl\|.patch` | toolkit `rsx_remaster_shader.c`, `PS3RECOMP_SHADER_MODS=<dir>\|...` (up to 32, first wins) | `user/shaders`, enabled mods last to first, then the remaster's own folder |
| `patches/*.ini` | data patches (be8..bef64, bytes, `expect` guards) | `work/port/modpatch.cpp`, applied by a port thread through `vm_base` | load order, later writes last |
| `files/` | loose files mirroring USRDIR; a `mod.json` mod without `modular.json` serves them too | `PS3_MODS` (composed in `modfmt::export_env`) | last enabled wins |

`modfmt::export_env` (called by `main()` after `port_settings_export`) composes these environment variables from
the enabled mods, so neither the remaster mod nor `settings.cpp` changed. A mod's textures and shaders are
found in its own folder and in the folders of its chosen options (patches only in the mod's own `patches/`).
`main()` calls `modpatch::on_elf_loaded` right after `ppu_load_elf`: it reads the ELF's segment table, refuses
writes into the executable segment (the code is recompiled ahead of time, so they would do nothing) and outside main
memory, checks the `expect` guards and applies; patches run once at load, once after a delay, or every ~16 ms.
Log: `[mods] <mod>: N texture(s)...`, `[modpatch] <mod>/<id>: applied ... (was ..)`, `... still holds ... after 10 s`.

**Clashes.** `modfmt::conflicts` finds two enabled mods that change the same loose file, `.xpps`, texture hash,
shader, Manager texture-patch offset, `xpps_patches` byte range or data patch bytes; the Mods tab lists them at
the top (both mods and the winner: the last in the list) and the log has `[mods] clash: ...`.

## Tests

- `work/port/tests/modfmt_test.cpp`: mod.json and modular.json, default and saved picks, the folders applied, every zip
  refusal on crafted zips, install, replace and uninstall, the environment handed to the file layer; the creator
  kit: the loaders' name rules, the Manager's patch names, folder composition for the texture and shader loaders,
  every kind of clash, patch toggles, the kit's zip extensions. Build and run:
  `c++ -std=c++17 -I work/port work/port/modfmt.cpp work/port/modpatch.cpp work/port/settings.cpp work/port/tests/modfmt_test.cpp -lz -o /tmp/mt && /tmp/mt`
  (also `modfmt_test` in `work/port/liftless/`).
- `work/port/tests/modpatch_test.cpp`: the patch text (every write type, apply modes, 20 kinds of error that refuse a
  patch), the segment rule against BCUS98125 01.00's table (and the real ELF with `PS3_TEST_ELF=work/EBOOT.elf`),
  guards and byte order against a fake memory, the toggles. `c++ -std=c++17 -I work/port work/port/modpatch.cpp work/port/settings.cpp work/port/tests/modpatch_test.cpp -o /tmp/mpt && /tmp/mpt`.
- `work/tests/modkit_test.py`: `work/tools/modkit.py`'s copies of the port's rules against the C++ ones
  (`tests/modkit_parity.cpp`, built on the fly), validate/new/pack on real folders, and the Mods tab's zip check
  on a packed mod.
- `runtime/ppu/tests/test_modfmt.cpp` (toolkit): the name rules, a synthetic
  `PACK` file with a texture patch, a chunk patch and a packed-file replacement, the refusal of a texture made for
  another version, and the TOC hiding of a synthetic PSARC. `c++ -std=c++20 -I runtime test_modfmt.cpp -lz`.
- `work/tests/modfmt_game.sh [shot]`: one game start with a mod made from the game's own Cole file (kept in `/tmp`,
  never committed), checking the build, the hidden TOC entry and the served file in the log.
- `work/tests/modsdk_game.sh`: two game starts (`flock /tmp/infamous-run.lock work/tests/modsdk_game.sh`): a texture
  dump, then two mods made with `modkit.py new` (a real texture by hash, a data patch, a clash, a refused code-segment
  patch); the log must show the texture loaded from the winning mod, the patch applied and held, the refusal and the clash.

## Not yet

- A clash between two mods is reported, not refused as the Manager does: both load and the later wins.
- Per-option preview pictures and the Manager's "Unlocker" are not part of this.
- Code patches: the game's code is recompiled ahead of time, so patches to its machine code do not apply; data
  patches (`patches/*.ini`) are the mechanism for values.
- Data patches are not toggled live (they follow the other options: the next start) and are read from the mod's own
  `patches/`, not from an option's folder.
