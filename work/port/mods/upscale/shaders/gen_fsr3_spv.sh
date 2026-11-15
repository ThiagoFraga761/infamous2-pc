#!/bin/sh
# Regenerates upscale_fsr3_spv.h: FSR 3.1.4's upscaler passes
# (third_party/ffx_sdk, FidelityFX SDK 1.1.4, MIT) as SPIR-V, with the
# resource tables the SDK's Vulkan backend binds by (FfxShaderBlob), in place
# of the permutation headers FidelityFX_SC.exe would make. Needs
# glslangValidator, spirv-val and python3.
#
# One permutation per pass, the one the mod asks for (upscale_fsr3.cpp):
# low-resolution motion vectors without jitter, LDR colour, plain 0..1 depth,
# no Lanczos table, no FP16, no wave64; the accumulate pass with and without
# sharpening. Vulkan 1.0 and no wave operations, like the FSR 2 passes: the
# port's device has no subgroup or FP16 features to count on.
set -eu
cd "$(dirname "$0")"
SDK=../third_party/ffx_sdk/sdk
SRC=$SDK/src/backends/vk/shaders/fsr3upscaler
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

base="-DFFX_GPU=1 -DFFX_GLSL=1 -DFFX_HALF=0 -DFFX_SPD_NO_WAVE_OPERATIONS=1
 -DFFX_FSR3UPSCALER_OPTION_UPSAMPLE_SAMPLERS_USE_DATA_HALF=0 -DFFX_FSR3UPSCALER_OPTION_ACCUMULATE_SAMPLERS_USE_DATA_HALF=0
 -DFFX_FSR3UPSCALER_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF=1 -DFFX_FSR3UPSCALER_OPTION_POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0
 -DFFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE=2 -DFFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE=0
 -DFFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT=0 -DFFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS=1
 -DFFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS=0 -DFFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH=0"
# FfxFsr3UpscalerPass value, file, sharpening
for p in "0 prepare_inputs 0" "1 luma_pyramid 0" "2 shading_change_pyramid 0" "3 shading_change 0" \
         "4 prepare_reactivity 0" "5 luma_instability 0" "6 accumulate 0" "7 accumulate 1" "8 rcas 0" \
         "9 debug_view 0" "10 autogen_reactive 0"; do
    set -- $p
    # shellcheck disable=SC2086
    glslangValidator -V --target-env vulkan1.0 -S comp -e main $base -DFFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING=$3 \
        -I"$SDK/include/FidelityFX/gpu" -o "$tmp/p$1.spv" "$SRC/ffx_fsr3upscaler_$2_pass.glsl" >"$tmp/log" ||
        { cat "$tmp/log" >&2; exit 1; }
    spirv-val --target-env vulkan1.0 "$tmp/p$1.spv"
done

python3 -I - "$tmp" <<'PY'
import struct, sys
tmp = sys.argv[1]

def words(path):
    b = open(path, "rb").read()
    return struct.unpack("<%dI" % (len(b) // 4), b)

def reflect(w):
    """Every descriptor the shader declares: (kind, name, binding, count, set)."""
    names, deco, types, consts, ptrs, var = {}, {}, {}, {}, {}, []
    used, in_fn = set(), False
    i = 5
    while i < len(w):
        op, n = w[i] & 0xFFFF, w[i] >> 16
        a = w[i + 1:i + n]
        if op == 54: in_fn = True     # OpFunction: from here on, what the code touches
        if in_fn: used.update(a)
        if op == 5:   # OpName
            s = b"".join(struct.pack("<I", x) for x in a[1:])
            names[a[0]] = s.split(b"\0")[0].decode()
        elif op == 71:   # OpDecorate
            deco.setdefault(a[0], {})[a[1]] = a[2] if len(a) > 2 else 1
        elif op in (25, 26, 27, 28, 29, 30, 21, 22, 23, 24):
            types[a[0]] = (op, a[1:])
        elif op == 43:   # OpConstant
            consts[a[1]] = a[2]
        elif op == 32:   # OpTypePointer
            ptrs[a[0]] = (a[1], a[2])
        elif op == 59:   # OpVariable
            var.append((a[0], a[1], a[2]))
        i += n
    out = []
    for tid, rid, sc in var:
        d = deco.get(rid, {})
        if 33 not in d: continue          # no Binding
        if rid not in used: continue      # declared, never read or written (the backend would want it bound)
        _, t = ptrs[tid]
        count = 1
        while types[t][0] in (28, 29):
            if types[t][0] == 28: count *= consts[types[t][1][1]]
            t = types[t][1][0]
        op, args = types[t]
        name = names.get(rid, "")
        if op == 25:   # OpTypeImage: sampled type, dim, depth, arrayed, ms, sampled
            dim, sampled = args[1], args[5]
            if dim == 5:   # texel buffer
                kind = "uavbuf" if sampled == 2 else "srvbuf"
            else:
                kind = "uav" if sampled == 2 else "srv"
        elif op == 27:
            kind = "srv"
        elif op == 26:
            kind = "sampler"
        elif op == 30:
            sd = deco.get(t, {})
            if sc == 2 and 2 in sd: kind = "cb"
            else: kind = "srvbuf" if name.startswith("r_") else "uavbuf"
        else:
            continue
        out.append((kind, name, d[33], count, d.get(34, 0)))
    return out

def array(name, w):
    o = ["static const uint32_t %s[%d] = {" % (name, len(w))]
    for i in range(0, len(w), 8):
        o.append("    " + ",".join("0x%x" % x for x in w[i:i + 8]) + ",")
    o.append("};")
    return "\n".join(o)

lic = open("../third_party/ffx_sdk/LICENSE.txt", encoding="utf-8").read().strip().splitlines()
kinds = ("cb", "srv", "uav", "srvbuf", "uavbuf", "sampler")
with open("upscale_fsr3_spv.h", "w") as f:
    f.write("/* FidelityFX FSR 3.1.4's upscaler passes as SPIR-V and their resource tables,\n"
            " * built by gen_fsr3_spv.sh from third_party/ffx_sdk (FidelityFX SDK 1.1.4,\n"
            " * https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) -- do not edit.\n *\n")
    for l in lic: f.write((" * " + l).rstrip() + "\n")
    f.write(" */\n#pragma once\n#include <stdint.h>\n\n")
    f.write("typedef struct ups_fsr3_tab { uint32_t n; const char* const* names; const uint32_t* bind; "
            "const uint32_t* count; const uint32_t* space; } ups_fsr3_tab;\n")
    f.write("typedef struct ups_fsr3_pass { const uint32_t* spv; uint32_t bytes; ups_fsr3_tab t[%d]; } ups_fsr3_pass;\n\n" % len(kinds))
    entries = []
    for p in range(11):
        w = words("%s/p%d.spv" % (tmp, p))
        f.write(array("ups_fsr3_p%d_spv" % p, w) + "\n")
        res = reflect(w)
        tabs = []
        for k in kinds:
            lst = sorted([r for r in res if r[0] == k], key=lambda r: r[2])
            if not lst:
                tabs.append("{ 0, 0, 0, 0, 0 }"); continue
            pre = "ups_fsr3_p%d_%s" % (p, k)
            f.write("static const char* const %s_n[] = { %s };\n" % (pre, ", ".join('"%s"' % r[1] for r in lst)))
            f.write("static const uint32_t %s_b[] = { %s };\n" % (pre, ", ".join(str(r[2]) for r in lst)))
            f.write("static const uint32_t %s_c[] = { %s };\n" % (pre, ", ".join(str(r[3]) for r in lst)))
            f.write("static const uint32_t %s_s[] = { %s };\n" % (pre, ", ".join(str(r[4]) for r in lst)))
            tabs.append("{ %d, %s_n, %s_b, %s_c, %s_s }" % (len(lst), pre, pre, pre, pre))
        entries.append("    { ups_fsr3_p%d_spv, (uint32_t)sizeof ups_fsr3_p%d_spv, { %s } }," % (p, p, ", ".join(tabs)))
        f.write("\n")
    f.write("/* Indexed by FfxFsr3UpscalerPass (FFX_FSR3UPSCALER_PASS_PREPARE_INPUTS .. _GENERATE_REACTIVE). */\n")
    f.write("static const ups_fsr3_pass ups_fsr3_passes[11] = {\n" + "\n".join(entries) + "\n};\n")
print("wrote upscale_fsr3_spv.h")
PY
