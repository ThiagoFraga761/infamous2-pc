#!/usr/bin/env python3
"""Writes the two water patches (variants differ in the reflection sample's sRGB flag) into a directory."""
import sys
out = sys.argv[1]

HEAD = r'''Water shading pass of New Marais and Empire City (docs/REMASTER.md, "Water"): refraction by depth
difference, a fresnel/specular LUT (rsx_tex[6]) indexed by N.H, the 256x256 reflection (rsx_tex[4]).
RM_WATER: 1 = the remaster water, 0 = the game's. RM_WATER_DETAIL: strength of a second, finer
normal-map layer (0 = none). RM_WATER_BLUR: 0..2, reflection softening with distance (0 = none).
RM_WATER_SPLIT: 1 = remaster on the right half of the screen only (A/B in one frame; a diagnostic).
Set by the remaster mod through PS3RECOMP_SHADER_DEFINES.

@@ find
PSOutput main(PSInput input) {
@@ replace
#ifndef RM_WATER
#define RM_WATER 1
#endif
#ifndef RM_WATER_DETAIL
#define RM_WATER_DETAIL 0.35
#endif
#ifndef RM_WATER_BLUR
#define RM_WATER_BLUR 1.0
#endif
#ifndef RM_WATER_SPLIT
#define RM_WATER_SPLIT 0
#endif
#define RM_ON ((RM_WATER) && (!(RM_WATER_SPLIT) || (input.tc2.x * RSX_FRAG_RCP_W) > 0.5))
/* The wave normal map is a 512x512 target without mips, sampled by world position: far away one
 * pixel covers many texels, which shimmers and makes the specular LUT sparkle. Four taps over the
 * pixel's own footprint (a rotated grid; close up the footprint is under a texel and the taps
 * collapse to the game's one bilinear sample) average the normal, which also shortens it the way a
 * mip chain would (Toksvig's effect). A second layer, rotated and 3.1x finer, adds the small
 * ripples the 512 map cannot hold; it fades out once its own footprint passes a texel and a half. */
float2 rm_water_n(Texture2D t, SamplerState s, float2 uv, bool on)
{
    float2 dx = ddx(uv), dy = ddy(uv);
    if (!on) return t.Sample(s, uv).yw;
    float2 a = t.Sample(s, uv + dx * 0.375 + dy * 0.125).yw;
    a += t.Sample(s, uv - dx * 0.125 + dy * 0.375).yw;
    a += t.Sample(s, uv - dx * 0.375 - dy * 0.125).yw;
    a += t.Sample(s, uv + dx * 0.125 - dy * 0.375).yw;
    a *= 0.25;
    if (RM_WATER_DETAIL > 0.0) {
        float2 u2 = float2(uv.x * 0.8387 - uv.y * 0.5446, uv.x * 0.5446 + uv.y * 0.8387) * 3.1 + float2(0.37, 0.61);
        uint w, h; t.GetDimensions(w, h);
        float2 g1 = ddx(u2) * float(w), g2 = ddy(u2) * float(w);
        float fp = max(length(g1), length(g2));
        float fade = saturate(2.0 - fp / 0.75);
        float2 d = t.Sample(s, u2).yw - 0.5;
        a += d * (RM_WATER_DETAIL * fade);
    }
    return a;
}
/* The reflection is 256 x scale (x R) wide for a 1280 x scale picture, so it is magnified and
 * crawls with the ripples. A rotated four-tap spread whose radius grows with distance softens it
 * where it is mirror-like only in the mind: close water keeps the game's sample. */
float4 rm_water_refl(Texture2D t, SamplerState s, float2 uv, float dist, bool on)
{
    if (!on || RM_WATER_BLUR <= 0.0) return t.Sample(s, uv);
    uint w, h; t.GetDimensions(w, h);
    float rad = (0.6 + 1.6 * saturate((dist - 400.0) / 5000.0)) * RM_WATER_BLUR;
    float2 px = rad / float2(w, h);
    float4 c = t.Sample(s, uv + float2(0.5, 1.5) * px);
    c += t.Sample(s, uv + float2(-1.5, 0.5) * px);
    c += t.Sample(s, uv + float2(-0.5, -1.5) * px);
    c += t.Sample(s, uv + float2(1.5, -0.5) * px);
    return c * 0.25;
}
PSOutput main(PSInput input) {
@@ end

@@ find
    { float4 _v = (float4)(rsx_tex[0].Sample(rsx_samp[0], ((r[0]).xyzw).xy)); r[2].yw = _v.yw; }
@@ replace
    { float2 _n = rm_water_n(rsx_tex[0], rsx_samp[0], ((r[0]).xyzw).xy, RM_ON); r[2].y = _n.x; r[2].w = _n.y; }
@@ end

@@ find
    float4 _o0 = h[0];
@@ replace
    float4 _o0 = h[0];
    if (RM_WATER_SPLIT && abs(input.tc2.x * RSX_FRAG_RCP_W - 0.5) < 0.0006) _o0 = float4(1.0, 0.0, 1.0, 1.0);
@@ end

'''
REFL = {
 "2401e875b4809c52": '''@@ find
    { float4 _v = (float4)(rsx_texop(rsx_tex[4].Sample(rsx_samp[4], ((r[3]).zwzz).xy), float4(0, 0, 0, 0), float4(1, 1, 1, 0), float4(0, 0, 0, 0), 0, 0)); h[4].xyz = _v.xyz; }
@@ replace
    { float4 _v = (float4)(rsx_texop(rm_water_refl(rsx_tex[4], rsx_samp[4], ((r[3]).zwzz).xy, length(input.tc0.xyz - fp_constants[2].xyz), RM_ON), float4(0, 0, 0, 0), float4(1, 1, 1, 0), float4(0, 0, 0, 0), 0, 0)); h[4].xyz = _v.xyz; }
@@ end
''',
 "5ee9dc0970b7367b": '''@@ find
    { float4 _v = (float4)(rsx_tex[4].Sample(rsx_samp[4], ((r[3]).zwzz).xy)); h[4].xyz = _v.xyz; }
@@ replace
    { float4 _v = (float4)(rm_water_refl(rsx_tex[4], rsx_samp[4], ((r[3]).zwzz).xy, length(input.tc0.xyz - fp_constants[2].xyz), RM_ON)); h[4].xyz = _v.xyz; }
@@ end
''',
}
for h, r in REFL.items():
    open(f"{out}/ps_{h}.patch", "w").write(HEAD + r)
