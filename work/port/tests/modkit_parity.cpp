/* Prints how modpatch.cpp / modfmt.cpp read a file, in a canonical text form, so work/tests/modkit_test.py
 * can check that tools/modkit.py reads it the same way.
 *   modkit_parity patch <file>   one line per patch
 *   modkit_parity names <file>   one line per file name in the file: the loaders' verdicts
 *   modkit_parity zip <file>     what the Mods tab's zip install makes of it */
#include "modfmt.h"
#include "modpatch.h"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>

extern "C" { uint8_t* vm_base = nullptr; uint32_t ppu_vm_size = 0; }

static std::string hex(const std::vector<uint8_t>& v)
{
    std::string o;
    char b[4];
    for (uint8_t x : v) { snprintf(b, sizeof b, "%02x", x); o += b; }
    return o;
}

int main(int argc, char** argv)
{
    if (argc < 3) return 2;
    if (std::string(argv[1]) == "zip") {
        const modfmt::ZipResult z = modfmt::zip_check(argv[2]);
        printf("Z ok=%d folder=%s files=%d left_out=%d err=%s\n", z.ok, z.folder.c_str(), z.files, z.left_out, z.err.c_str());
        return 0;
    }
    std::ifstream f(argv[2], std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (std::string(argv[1]) == "patch") {
        for (const modpatch::Patch& p : modpatch::parse_text(text, "t.ini", nullptr)) {
            printf("P id=%s err=%d when=%s delay=%u rodata=%d def=%d writes=", p.id.c_str(), p.err.empty() ? 0 : 1,
                   p.when == modpatch::LOAD ? "load" : p.when == modpatch::FRAME ? "frame" : "after", p.delay_ms, p.rodata, p.def_on);
            for (const modpatch::Write& w : p.writes) printf("%s:%08x:%s;", modpatch::op_name(w.op), w.addr, hex(w.bytes).c_str());
            printf(" guards=");
            for (const modpatch::Guard& g : p.guards) printf("%08x:%s;", g.addr, hex(g.bytes).c_str());
            printf(" check=%d\n", modpatch::check(p, modpatch::default_layout()).empty() ? 0 : 1);
        }
        return 0;
    }
    std::istringstream in(text);
    std::string n;
    while (std::getline(in, n)) {
        if (n.empty()) continue;
        uint64_t k = 0, h = 0; bool ps = false, pa = false;
        const bool t = modfmt::tex_pack_key(n, &k), s = modfmt::shader_file_name(n, &h, &ps, &pa);
        uint32_t off = 0, ab = 0, co = 0; int w = 0, hh = 0, m = 0, idx = 0; std::string fmt; bool ch = false;
        const bool tp = modfmt::parse_tex_patch_name(n, off, w, hh, fmt, m), xp = modfmt::parse_xpps_patch_name(n, idx, ab, ch, co);
        printf("N %s tex=%d:%016llx shader=%d:%016llx:%d:%d texpatch=%d:%08x:%d:%d:%s:%d xpps=%d:%d:%08x:%d:%08x\n", n.c_str(), t, (unsigned long long)(t ? k : 0),
               s, (unsigned long long)(s ? h : 0), s ? ps : 0, s ? pa : 0, tp, tp ? off : 0, tp ? w : 0, tp ? hh : 0, tp ? fmt.c_str() : "", tp ? m : 0,
               xp, xp ? idx : 0, xp ? ab : 0, xp ? ch : 0, xp ? co : 0);
    }
    return 0;
}
