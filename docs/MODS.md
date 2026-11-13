# Mods

The port loads player mods from the `mods/` folder next to `disc/` (or the folder
in `PS3_MODS_DIR`). Turn them on or off in the **Mods** tab of the launcher or of
the in-game menu (F1). They take effect the next time the game opens.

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

Only whole files are replaced. Most of the game's data lives inside `.psarc`
archives (`cache/psarc/`), so a mod that changes something inside one ships the
whole rebuilt archive. Loose files such as the Bink videos in `movies/` can be
replaced one by one.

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

## Not yet

- Code patches: the game's code is recompiled ahead of time, so patches to its
  machine code do not apply; data patches would need their own mechanism.
