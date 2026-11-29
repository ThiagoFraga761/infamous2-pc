# Water, reflections and specular: visual pass for the remaster

## Request
Make the water, its reflection and reflective/specular surfaces look clearly better in the
remaster, without changing the art direction, with a small GPU cost. Each change behind a
remaster option, measured (PS3RECOMP_VK_GPUPROF=1) and A/B'd with screenshots.

## Findings (updated as measured)
- Water = two passes over the same mesh (docs/NOTES.md "## Water"): shading pass into
  `0x003B0000` (reads scene, 256x256 reflection `0x0F6F0000`, scene depth, 512x512 normal map),
  copy pass sampling `0x003B0000`.
- A headless run of the fixed test save (Floodtown start, a street) dumps 276 shaders, 16 of them into
  `0x003B0000`, none of them the water: the water pipeline is only built when the water is drawn,
  so the water shader has to be dumped standing at water.
- Reflection size: `vk_target_scale` gives 256x256 targets `res_scale * PS3RECOMP_REFLECT_SCALE`
  (cap 2). The reflection draws with the canvas zeta (1280x720 x scale); a colour target taller
  than the zeta (256*R > 720 => R > 2) falls to `vk_eng_scratch_depth`, which is cleared only when
  created.

## Options considered / decisions
Filled in as the work lands (see the report and docs/REMASTER.md "Water and reflections").

## Identification (measured)
- Water shading pass = `ps_2401e875b4809c52` and `ps_5ee9dc0970b7367b` (same text; the second reads the
  reflection `rsx_tex[4]` without the sRGB decode flag). Proved by patching both to output magenta: the canal
  by the tram line and the pier water turn magenta (work/runs/water/shots3, frame 17929).
- Reads: tex2 depth (screen uv), tex1 ripple buffer (screen uv, signed), tex0 normal map at world xy x c4.x,
  tex3 refracted scene (sRGB decode), tex4 reflection (screen uv - n*c24.x), tex5 mask, tex6 fresnel/spec LUT.
  Depth-difference thickness drives the refraction offset and the murk colour (c23 mix), foreground rejection
  `cc0 = refracted depth < water depth`.
- How the water was reached headless: coop autoplay (tests/autoplay.py copy with only `p2_water` in the joint
  table) writes a trace; `--replay` of that trace reaches the canal at ~frame 17900 (6 min run).
