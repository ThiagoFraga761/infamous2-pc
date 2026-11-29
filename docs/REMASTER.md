# Remaster (mod)

A better picture than the PS3's with the art exactly as designed: no
repainting, no generated content, the game's own textures, models and shaders
unless the player puts his own in. It is a built-in mod (docs/MODS.md): its own
sources, `-DINFAMOUS_MOD_REMASTER=ON` (default) to build it, `[mods] remaster
= 0|1` to switch it at run time (1 when the key is absent). **Off, or not
built, the port draws what the PS3 drew** — that is the "Original" picture;
there is no Original preset to keep in sync.

Where it lives:

| Part | Files |
|---|---|
| Settings, export to variables, Mods-tab block | `work/port/mods/remaster/remaster_mod.{h,cpp}` |
| Hooks in the base port | `settings.cpp` (`remaster_mod_export` at the end of `port_settings_export`), `ui.cpp` (`remaster_mod_ui` in the Mods tab), both under `#ifdef INFAMOUS_MOD_REMASTER`, on the game's target only |
| Draw distance | `work/port/lod_scale.h`, read by `jobbc11_native.c` and `job207_native.c` |
| Texture packs | `libs/video/rsx_remaster_texpack.{h,c}` (toolkit fork) + `eng_texpack_*` in `rsx_draw_engine.c` |
| Shader dump / patches | `libs/video/rsx_remaster_shader.{h,c}` + the pipeline build in `rsx_draw_engine.c`, F7 in `rsx_ui.cpp` |
| Shadow map, reflection, PCF, AF, particles | already in the renderer (`vk_target_scale`, `rsx_fp_decompiler.c` `rsx_shadow`, `vk_eng_sampler`), opt-in by variable |

Every renderer hook reads a variable once and does nothing when it is unset;
the mod is the only thing that sets them from `settings.ini`.

## Options (`[mod.remaster]`)

| Key | Values | Variable | Recommended |
|---|---|---|---|
| `aniso` | 0 (the game's), 2, 4, 8, 16 | `PS3RECOMP_ANISO` | 16 |
| `fullres_particles` | 0/1 | `PS3RECOMP_FULLRES_PARTICLES` | 1 |
| `shadow_scale` | 1..4: the 1024x1024 shadow map at S x the resolution scale | `PS3RECOMP_SHADOW_SCALE` | 2 |
| `shadow_pcf` | 2 (the RSX's 2x2), 3, 5 | `PS3RECOMP_SHADOW_PCF` | 5 |
| `reflect_scale` | 1..2: the 256x256 water reflection | `PS3RECOMP_REFLECT_SCALE` | 2 |
| `draw_distance` | 25..400 (% of the game's; below 100 = fewer draws, for a GPU-bound machine) | `PS3RECOMP_LOD_SCALE` | 100 |
| `texture_pack` | 0/1: `user/texpack/` | `PS3RECOMP_TEXPACK_DIR` | 1 |
| `texture_dump` | 0/1: `user/texdump/` | `PS3RECOMP_TEXPACK_DUMP` | 0 |
| `shader_mods` | 0/1: `user/shaders/`, then the mod's `mods/remaster/shaders/` | `PS3RECOMP_SHADER_MODS` | 1 |
| `shader_dump` | 0/1: `user/shader_dump/` | `PS3RECOMP_SHADER_DUMPDIR` | 0 |

"Valores recomendados" in the Mods tab writes the right-hand column. All of
them take effect the next time the game opens. Before this mod,
`[mods] aniso` and `[mods] fullres_particles` were base options (on by
default); the mod reads those old values until its own keys are written, and
the base no longer exports them.

## Measurements

All in the heavy area (`work/runs/heavy_bench.sh`: a copy of the newest save,
standing where it loads, a street in New Marais at night), 2x resolution
scale (2560x1440 internal), headless, RX 9070 XT, `work/port/build-vk` at
ec73ef8. Steady fps = the mean after the first 11 seconds of a 230 s run.
`work/runs/remaster_ab.sh` runs the set: each run under
`flock -x /tmp/infamous-perf.lock`, started only with the 1-minute load
below 3 and no other game instance, its peak load logged (the game alone
reads 6-7.7; a run above 8 is redone). Two runs of the same configuration
differ by up to 2.7 fps, so a cost under ~3% is within noise.

| Configuration | Steady fps (runs) | Cost against 77.05 |
|---|---|---|
| Original (mod off) | 77.1, 77.0 | — |
| **Recommended** | 77.6, 74.9 | −1.0% |
| `aniso = 16` | 74.9 | −2.8% |
| `fullres_particles = 1` | 74.1 | −3.8% |
| `shadow_scale = 2` | 75.7 | −1.8% |
| `shadow_pcf = 5` | 76.2 | −1.1% |
| `reflect_scale = 2` | 76.9 | −0.2% |
| `draw_distance = 150` | 46.8 | −39% |

Runs (local, `work/runs/`): original `heavy_031819`, `heavy_034528`;
recommended `heavy_033618`, `heavy_035438`; shadow2 `heavy_040349`; pcf5
`heavy_041259`; aniso `heavy_045453`; particles `heavy_055140`; lod150
`heavy_062719`; reflect2 `heavy_063549` (the first try, `heavy_043205`, peaked at load 8.6 and was redone). A first series taken earlier the same
night without the lock (another agent's builds and benches shared the CPU,
load up to 13) gave 75.7 original and the same ordering; it is not used.

The texture-pack run (`heavy_024844`, 12 textures) is functional only: it ran
without the lock, so its fps is not a measurement.

Screenshots (`docs/screenshots/remaster/`), the engine's own
(`PS3RECOMP_ENG_SHOT`: the guest-size 1280x720 frame, so differences finer
than one guest pixel are averaged away):

- `ab_original_vs_remaster.jpg`: the whole frame at the same frame number,
  Original (`heavy_031819`) left, Recommended (`heavy_033618`) right.
- `ab_texpack.jpg`: the alley floor, the game's texture (`heavy_024454`) left,
  the 12-texture test pack (`heavy_024844`) right. The replacement is in; the
  model (remacri) also smoothed the small stains away, which is a change of
  art: a pack should use a model that keeps detail, or be checked by eye.
- `ab_aniso.jpg`: the pavement, AF off (`heavy_012724`) and 16x
  (`heavy_015024`), from the first series (image only).

What the numbers say:

- Shadow and reflection resolution, the wider shadow filter, AF and
  full-resolution particles cost 0-4% each, together about 1% (within
  noise) in this view.
- The draw distance is the one expensive knob: at 150% the scene walker
  emits 37% more draw items per job (302 against 221 in bc11), and the RSX
  thread, already the bottleneck in this area, pays for each: −39%. In this
  view nothing new reaches the screen, so it stays at 100% in the
  recommended set; it is there for players with CPU to spare looking across
  the city.
- At night, under street lights, the sun's shadow map barely shows: the
  shadow options pay off in daylight. Their daylight A/B is still to be
  taken (the bench save is at night).

## Draw distance (`lod_scale.h`)

The scene is walked by two SPU jobs the port runs natively: bc11 (the tree of
groups, LOD switches and instances) and 207 (flat instance lists). Both cull
by `size^2 < distance^2 * ratio` (header +0x78 / +0x3C) and bc11 switches LOD
bands at radii read from header +0x54[b] and tests "inside radius" spheres
(op 19). With `PS3RECOMP_LOD_SCALE=k` the radii are multiplied by k and the
ratio divided by k^2, in the native walk only: a job that falls back to the
SPU keeps the game's distances, and the compare mode (`=2`) forces 1. Radii
of 2^62 and above (the game's "always" values) are left alone, so k never
pushes one into the overflow that makes a job fall back. Logged as
`[bc11] draw distance x1.50`. 207's per-box LOD levels come precomputed from
the PPU and are not scaled.

k below 1 (down to 0.25, `draw_distance = 25..99`) runs the same arithmetic
the other way: LODs switch and small props drop out closer to the camera. Not
measured yet (needs the device): expect fewer draws on the GPU and the RSX
thread, and nearer pop-in; op 19's "inside radius" tests shrink too, so a
volume the game uses to decide what is visible indoors may stop containing
the camera at the low end. A size-to-distance ratio within 2^4 of overflowing
is left alone (`lod_scale_ratio_ok`).

## Texture packs (`rsx_remaster_texpack.c`)

A 2D texture in RGBA8 or DXT1/3/5 (what the backend keeps as RGBA8 or BC1-3:
nearly every material texture) is named by a 64-bit hash of its level-0
bytes as the guest stores them, its format byte and its size, so the name is
the same wherever the game loads it and in every run.

- Dump: the name's first sight writes `<16 hex>_<w>x<h>.png` (RGBA, level 0,
  DXT decoded on the CPU) on a worker thread; at most 256 MB waiting. The
  heavy area wrote 774 textures (114 MB) in one 170 s run (`heavy_020505`,
  functional; no fps claim).
- Load: `<16 hex>*.png` in the pack folder (any suffix, any size). On first
  sight of that name the worker decodes the PNG (stb_image, already in the
  build) and builds the mip chain; until then the game's texture is drawn,
  and the frame after it is ready the cache entry's handle becomes an RGBA8
  texture with the game texture's remap and format byte (same swizzle,
  sampled through the same sampler: the guest's LOD clamp still applies).
  When the guest rewrites a replaced texture (streaming reuses the slot), the
  game's image comes back and the new bytes are looked up again. Cube maps,
  render targets and the per-frame SPU textures are never named.
- Upscaling: any tool that keeps file names. The test pack was 12 floor and
  wall textures through Real-ESRGAN ncnn (`remacri-4x`), then Lanczos down to
  2x (a 1024x1024 texture becomes 2048x2048, 21 MB of VRAM with mips; the
  pack is uncompressed RGBA8).
- Nothing ships: the folder is the player's.

## Shader dump and patches (`rsx_remaster_shader.c`)

Every guest pipeline's two shaders, as the backend compiles them (decompiled
HLSL, after the alpha-test and vertex-pulling rewrites), are named by a 64-bit
FNV-1a of the text: `vs_<hash>.hlsl`, `ps_<hash>.hlsl`.

- Dump: each new name once, plus `index.txt` with one line per pipeline:
  its two names and the target it was built for (`rt 0x<offset> <w>x<h> fmt
  <n>`), so a pass is found by what it draws into. 302 shaders in the heavy
  area.
- Override: `<name>.hlsl` replaces the text; `<name>.patch` edits it with
  `@@ find` / `@@ replace` / `@@ end` blocks (first match each; a block that
  does not match is logged and skipped). Folders in order, first wins:
  `user/shaders/`, then `work/port/mods/remaster/shaders/` (found from the
  executable; `PS3RECOMP_REMASTER_SHADERS` overrides). A text that does not
  build is retried as the original.
- F7 in game: the folders are scanned again and every pipeline whose files
  changed (added, edited, removed) is released and rebuilt at its next draw.
- The decompiler already runs the RSX's half-precision registers (`h0..h47`)
  as fp32 (`float4 h[48]`, `rsx_fp_decompiler.c`), so the "full precision"
  option the PS3 lacks is simply how every program runs here; there is no
  fp16 to remove.
- A hash names the decompiler's text: a decompiler change that rewrites a
  program orphans its patch (no `[shader mods] ... applied` line for it).

## What is not here yet

- Shaders written for the remaster through the hook (wet-street specular,
  emissive/neon, a dither in the tonemap pass against banding): the hook and
  the index are in; the passes still have to be picked out of `index.txt` in
  a daytime and a rain scene and A/B'd.
- Daytime A/B of the shadow options, and a closer look at the reflection on
  open water (the bench view has neither).
- Post shaders the PS3 never had (GTAO, SSR on wet streets, grading): a pass
  of their own in the present chain, which the upscaler mod owns; to be done
  with it, after its motion vectors land.
- Texture packs compressed on load (BC7) for large packs; today a 4x pack of
  the whole city would not fit in VRAM uncompressed.
- HDR output / wider intermediates: every colour target the game drew in the
  heavy area is RGBA8 (`fmt 3` on all 302 pipelines in the shader index:
  the scene at `0x00AB8000`, the two 1280x720 front buffers at `0x003B0000`
  and `0x00734000` (`0x384000` apart, the flip pair), the shadow map at
  `0x0F2F0000`, the reflection at `0x0F6F0000`). The game's "HDR" is an
  encoding in 8-bit targets, so widening one changes what the next pass
  decodes; it needs the encoding read out of the passes first. The cheaper
  fix for banding is a dither in the last pass into the front buffer, by
  shader patch; that pass is not yet pinned down among the 16 programs that
  draw into `0x003B0000` (most are HUD).
