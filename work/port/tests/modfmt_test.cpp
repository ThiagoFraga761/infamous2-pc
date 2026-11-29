/* modfmt.cpp: mod.json / modular.json, the default and saved picks, the
 * folders a mod applies, the zip checks (zip-slip, programs, sizes, CRC, the
 * game named in mod.json) and the install / replace / uninstall, all on a
 * synthetic mod made here (no game data).
 *   c++ -std=c++17 -I.. ../modfmt.cpp ../modpatch.cpp ../settings.cpp modfmt_test.cpp -lz -o /tmp/mt && /tmp/mt */
#include "modfmt.h"
#include "modpatch.h"
#include "settings.h"

#include <zlib.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

extern "C" { uint8_t* vm_base = nullptr; uint32_t ppu_vm_size = 0; }   /* modpatch.cpp reads the guest's memory through these */
namespace fs = std::filesystem;
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* A minimal zip writer: deflated or stored entries, local header + central directory. */
struct Z {
    std::string out;
    struct E { std::string name; uint32_t crc, cs, us, off; uint16_t method; };
    std::vector<E> es;
    static void p16(std::string& s, unsigned v) { s += (char)(v & 255); s += (char)(v >> 8); }
    static void p32(std::string& s, uint32_t v) { p16(s, v & 0xFFFF); p16(s, v >> 16); }
    void add(const std::string& name, const std::string& data, bool use_deflate = true)
    {
        std::string comp = data;
        uint16_t m = 0;
        if (use_deflate && !data.empty()) {
            z_stream zs; memset(&zs, 0, sizeof zs);
            deflateInit2(&zs, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
            comp.resize(deflateBound(&zs, (uLong)data.size()));
            zs.next_in = (Bytef*)data.data(); zs.avail_in = (uInt)data.size();
            zs.next_out = (Bytef*)&comp[0]; zs.avail_out = (uInt)comp.size();
            deflate(&zs, Z_FINISH);
            comp.resize(zs.total_out);
            deflateEnd(&zs);
            m = 8;
        }
        E e{ name, (uint32_t)crc32(0, (const Bytef*)data.data(), (uInt)data.size()), (uint32_t)comp.size(), (uint32_t)data.size(), (uint32_t)out.size(), m };
        p32(out, 0x04034b50); p16(out, 20); p16(out, 0); p16(out, m); p16(out, 0); p16(out, 0);
        p32(out, e.crc); p32(out, e.cs); p32(out, e.us); p16(out, (unsigned)name.size()); p16(out, 0);
        out += name; out += comp;
        es.push_back(e);
    }
    std::string finish()
    {
        std::string s = out;
        const uint32_t cd = (uint32_t)s.size();
        for (const E& e : es) {
            p32(s, 0x02014b50); p16(s, 20); p16(s, 20); p16(s, 0); p16(s, e.method); p16(s, 0); p16(s, 0);
            p32(s, e.crc); p32(s, e.cs); p32(s, e.us); p16(s, (unsigned)e.name.size()); p16(s, 0); p16(s, 0);
            p16(s, 0); p16(s, 0); p32(s, 0); p32(s, e.off);
            s += e.name;
        }
        const uint32_t cds = (uint32_t)s.size() - cd;
        p32(s, 0x06054b50); p16(s, 0); p16(s, 0); p16(s, (unsigned)es.size()); p16(s, (unsigned)es.size());
        p32(s, cds); p32(s, cd); p16(s, 0);
        return s;
    }
};
static void write(const std::string& p, const std::string& d)
{
    fs::create_directories(fs::path(p).parent_path());
    FILE* f = fopen(p.c_str(), "wb");
    fwrite(d.data(), 1, d.size(), f);
    fclose(f);
}
static const char* kModJson = "{ \"game\": \"inf2\", \"name\": \"Red Jacket\", \"author\": \"someone\", \"version\": \"1.2\", // comment\n"
                              "  \"description\": \"synthetic\", }";
static const char* kModular =
    "{ \"modules\": [ { \"id\": \"base\", \"name\": \"Base\", \"paths\": [\"options/base\"] } ],\n"
    "  \"groups\": [ { \"id\": \"color\", \"name\": \"Color\", \"type\": \"dropdown\", \"options\": [\n"
    "       { \"id\": \"red\", \"name\": \"Red\", \"paths\": [\"options/red\"] },\n"
    "       { \"id\": \"blue\", \"name\": \"Blue\", \"paths\": [\"options\\\\blue\"] } ] },\n"
    "     { \"id\": \"extras\", \"name\": \"Extras\", \"type\": \"toggle\", \"options\": [\n"
    "       { \"id\": \"glow\", \"name\": \"Glow\", \"paths\": [\"options/glow\"] },\n"
    "       { \"id\": \"evil;id\", \"name\": \"Bad id\", \"paths\": [\"../outside\"] } ] } ] }";

int main()
{
    char dir[] = "/tmp/modfmt_test.XXXXXX";
    if (!mkdtemp(dir)) return 2;
    const std::string root = dir, mods = root + "/mods";
    fs::create_directories(mods);

    /* a mod with options on disk */
    const std::string m1 = mods + "/Red Jacket";
    write(m1 + "/mod.json", kModJson);
    write(m1 + "/modular.json", kModular);
    write(m1 + "/options/base/cole.xpps", "BASE");
    write(m1 + "/options/red/texture_patches/cole.xpps/data00000100_t_16x16_DXT1_m1.dds", "x");
    write(m1 + "/options/blue/xpps_patches/cole.xpps/file_1_00000200.bin", "y");
    write(m1 + "/options/glow/cole2.xpps", "G");

    modfmt::Info info;
    CHECK(modfmt::read_info(mods, "Red Jacket", info));
    CHECK(info.manager && info.err.empty() && info.name == "Red Jacket" && info.version == "1.2" && info.game == "inf2");
    CHECK(info.groups.size() == 3);                                   /* modules, color, extras */
    CHECK(info.groups[1].dropdown && info.groups[1].opts.size() == 2 && !info.groups[2].dropdown);
    CHECK(info.groups[1].opts[1].paths[0] == "options/blue");        /* '\' read as '/' */
    CHECK(info.groups[2].opts[1].id == "evil_id");                     /* no separators in saved ids */

    /* picks: nothing saved = every toggle and each dropdown's first option */
    std::set<std::string> p = modfmt::picks(info, "", false);
    CHECK(p.count("base") && p.count("red") && !p.count("blue") && p.count("glow"));
    p = modfmt::picks(info, "blue,glow", true);                        /* a saved choice */
    CHECK(!p.count("red") && p.count("blue") && p.count("glow") && !p.count("base"));
    CHECK(modfmt::picks_text(p) == "blue,glow");
    p = modfmt::picks(info, "-", true);                                /* all toggles off, dropdown keeps its first */
    CHECK(p.size() == 1 && p.count("red"));

    /* the folders applied: only those of the chosen options, inside the mod */
    std::vector<std::string> r = modfmt::roots(mods, info, modfmt::picks(info, "blue", true));
    CHECK(r.size() == 1 && r[0] == m1 + "/options/blue");
    r = modfmt::roots(mods, info, modfmt::picks(info, "", false));
    CHECK(r.size() == 3);                                              /* base, glow, red (sorted) */
    modfmt::Counts c = modfmt::count(m1 + "/options/red");
    CHECK(c.tex == 1 && c.whole == 0 && c.xpps == 0);
    c = modfmt::count(m1 + "/options/blue"); CHECK(c.xpps == 1);
    c = modfmt::count(m1 + "/options/base"); CHECK(c.whole == 1);

    /* a mod with no options applies files/ ; a plain mod is not a Manager mod */
    write(mods + "/Plain/files/movies/x.bik", "B");
    CHECK(!modfmt::read_info(mods, "Plain", info) && !info.manager);
    write(mods + "/Opt-less/mod.json", "{\"game\":\"inf2\"}");
    write(mods + "/Opt-less/files/a.xpps", "A");
    CHECK(modfmt::read_info(mods, "Opt-less", info));
    r = modfmt::roots(mods, info, {});
    CHECK(r.size() == 1 && r[0] == mods + "/Opt-less/files");
    write(mods + "/Other/mod.json", "{\"game\":\"inf1\"}");
    CHECK(modfmt::read_info(mods, "Other", info) && !info.err.empty());

    /* paths from outside */
    std::string out, why;
    CHECK(modfmt::safe_rel("a/b.xpps", out, &why) && out == "a/b.xpps");
    CHECK(modfmt::safe_rel("a\\b.xpps", out, &why) && out == "a/b.xpps");
    CHECK(!modfmt::safe_rel("../x", out, &why));
    CHECK(!modfmt::safe_rel("a/../../x", out, &why));
    CHECK(!modfmt::safe_rel("/etc/passwd", out, &why));
    CHECK(!modfmt::safe_rel("C:/x", out, &why));
    CHECK(!modfmt::safe_rel("a/NUL.txt", out, &why));
    CHECK(!modfmt::safe_rel("a/b:stream", out, &why));
    CHECK(!modfmt::safe_rel("a/b ", out, &why));
    CHECK(!modfmt::safe_rel("caf\xC3\xA9", out, &why));

    /* a good zip */
    const std::string zdir = root + "/zips";
    fs::create_directories(zdir);
    {
        Z z;
        z.add("Blue Cape/mod.json", "{\"game\":\"inf2\",\"name\":\"Blue Cape\"}");
        z.add("Blue Cape/files/cole.xpps", std::string(5000, 'Q'));
        z.add("Blue Cape/files/texture_patches/cole.xpps/data00000100_t_16x16_DXT1_m1.dds", "d", false);
        z.add("Blue Cape/preview.png", "png");
        z.add("Blue Cape/notes.psd", "left out");
        write(zdir + "/good.zip", z.finish());
    }
    modfmt::ZipResult zr = modfmt::zip_check(zdir + "/good.zip");
    CHECK(zr.ok && zr.folder == "Blue Cape" && zr.name == "Blue Cape" && zr.files == 4 && zr.left_out == 1);
    zr = modfmt::zip_install(zdir + "/good.zip", mods, false);
    CHECK(zr.ok);
    CHECK(fs::exists(mods + "/Blue Cape/mod.json") && fs::file_size(mods + "/Blue Cape/files/cole.xpps") == 5000);
    CHECK(!fs::exists(mods + "/Blue Cape/notes.psd"));
    zr = modfmt::zip_install(zdir + "/good.zip", mods, false);        /* there already: only replace */
    CHECK(!zr.ok);
    zr = modfmt::zip_install(zdir + "/good.zip", mods, true);
    CHECK(zr.ok);
    int hidden = 0;
    for (auto& e : fs::directory_iterator(mods)) if (e.path().filename().string()[0] == '.') hidden++;
    CHECK(hidden == 0);                                                /* no .installing- / .replaced- left behind */
    {   /* the zip's own name when mod.json is at the top */
        Z z; z.add("mod.json", "{\"game\":\"inf2\",\"name\":\"Top Level\"}");
        z.add("files/a.xpps", "A");
        write(zdir + "/Top Level.zip", z.finish());
        zr = modfmt::zip_install(zdir + "/Top Level.zip", mods, false);
        CHECK(zr.ok && zr.folder == "Top Level" && fs::exists(mods + "/Top Level/files/a.xpps"));
    }

    /* refusals: nothing is written */
    auto refuse = [&](const char* label, Z& z, const char* needle) {
        write(zdir + "/bad.zip", z.finish());
        const modfmt::ZipResult b = modfmt::zip_check(zdir + "/bad.zip");
        if (b.ok || b.err.find(needle) == std::string::npos) { printf("FAIL %s: %s\n", label, b.err.c_str()); fails++; }
    };
    { Z z; z.add("x/mod.json", "{\"game\":\"inf2\"}"); z.add("x/../../evil.xpps", "e"); refuse("zip-slip", z, "path"); }
    { Z z; z.add("x/mod.json", "{\"game\":\"inf2\"}"); z.add("/abs.xpps", "e"); refuse("absolute", z, "absolute"); }
    { Z z; z.add("x/mod.json", "{\"game\":\"inf2\"}"); z.add("x\\..\\..\\evil.xpps", "e"); refuse("backslash slip", z, "path"); }
    { Z z; z.add("x/mod.json", "{\"game\":\"inf2\"}"); z.add("x/run.exe", "MZ"); refuse("program", z, "program"); }
    { Z z; z.add("x/mod.json", "{\"game\":\"inf2\"}"); z.add("x/setup.sh", "#!"); refuse("script", z, "program"); }
    { Z z; z.add("x/mod.json", "{\"game\":\"inf1\"}"); refuse("other game", z, "inFAMOUS, not"); }
    { Z z; z.add("x/mod.json", "{\"name\":\"nogame\"}"); refuse("no game", z, "name the game"); }
    { Z z; z.add("x/a.xpps", "a"); refuse("no mod.json", z, "no mod.json"); }
    { Z z; z.add("a/mod.json", "{\"game\":\"inf2\"}"); z.add("b/mod.json", "{\"game\":\"inf2\"}"); refuse("two mods", z, "more than one"); }
    { Z z; z.add("x/mod.json", "{\"game\":\"inf2\"}"); z.add("x/A.xpps", "1"); z.add("x/a.xpps", "2"); refuse("duplicate", z, "two files"); }
    { Z z; z.add("x/mod.json", "{\"game\":\"inf2\"}"); z.add("x/NUL", "n"); refuse("device", z, "device"); }
    {   /* a CRC that does not match */
        Z z; z.add("x/mod.json", "{\"game\":\"inf2\"}", false); z.add("x/a.xpps", "AAAA", false);
        std::string s = z.finish();
        const size_t at = s.find("AAAA"); s[at] = 'B';
        write(zdir + "/crc.zip", s);
        modfmt::ZipResult b = modfmt::zip_install(zdir + "/crc.zip", mods, false);
        CHECK(!b.ok && b.err.find("CRC") != std::string::npos);
        CHECK(!fs::exists(mods + "/x"));
        hidden = 0;
        for (auto& e : fs::directory_iterator(mods)) if (e.path().filename().string()[0] == '.') hidden++;
        CHECK(hidden == 0);                                            /* the half-written folder is gone */
    }
    CHECK(!fs::exists(root + "/evil.xpps") && !fs::exists("/tmp/evil.xpps"));
    CHECK(!modfmt::zip_check(zdir + "/missing.zip").ok);
    write(zdir + "/notzip.zip", "this is not a zip file at all, just text, long enough to pass the size gate");
    CHECK(!modfmt::zip_check(zdir + "/notzip.zip").ok);

    /* uninstall: a real folder directly inside mods/ only */
    std::string err;
    CHECK(!modfmt::uninstall(mods, "../zips", err));
    CHECK(!modfmt::uninstall(mods, "", err));
    CHECK(!modfmt::uninstall(mods, "Nothing", err));
    CHECK(modfmt::uninstall(mods, "Blue Cape", err) && !fs::exists(mods + "/Blue Cape"));

    /* the environment handed to the file layer: enabled mods, in load order, with their picks */
    setenv("PS3_MODS_DIR", mods.c_str(), 1);
    port_settings s;
    port_settings_defaults(&s);
    snprintf(s.mods_on, sizeof s.mods_on, "Opt-less, Red Jacket,Plain,Other,missing");
    port_mod_opt_set(modfmt::section_of("Red Jacket").c_str(), "pick", "blue");
    const std::string env = modfmt::roots_env(&s);
    CHECK(env == mods + "/Opt-less/files|" + m1 + "/options/blue");   /* Plain: no mod.json; Other: another game */

    /* ---- the creator's kit: textures/, shaders/, patches/, files/ in one mod folder ---- */
    {
        uint64_t k = 0; bool ps = false, pa = false; uint64_t h = 0;
        CHECK(modfmt::tex_pack_key("0123456789abcdef_64x64.png", &k) && k == 0x0123456789abcdefull);
        CHECK(modfmt::tex_pack_key("0123456789ABCDEF.dds", &k) && k == 0x0123456789abcdefull);
        CHECK(modfmt::tex_pack_key("0123456789abcdef-x.PNG", nullptr));
        CHECK(!modfmt::tex_pack_key("0123456789abcdef.jpg", nullptr));         /* only png / dds */
        CHECK(!modfmt::tex_pack_key("0123456789abcdef.Png", nullptr));         /* the loader's exact-case test */
        CHECK(!modfmt::tex_pack_key("0123456789abcdeg_1.png", nullptr));
        CHECK(!modfmt::tex_pack_key("0123456789abcdefx.png", nullptr));        /* char 17 must be _ . - */
        CHECK(!modfmt::tex_pack_key("123456789abcdef.png", nullptr));
        CHECK(modfmt::shader_file_name("ps_5436b45c32b0505f.patch", &h, &ps, &pa) && h == 0x5436b45c32b0505full && ps && pa);
        CHECK(modfmt::shader_file_name("vs_0000000000000001.hlsl", &h, &ps, &pa) && h == 1 && !ps && !pa);
        CHECK(!modfmt::shader_file_name("vs_0000000000000001.HLSL", nullptr, nullptr, nullptr));
        CHECK(!modfmt::shader_file_name("xs_0000000000000001.hlsl", nullptr, nullptr, nullptr));
        CHECK(!modfmt::shader_file_name("vs_000000000000001.hlsl", nullptr, nullptr, nullptr));
        uint32_t off; int w, hh, mips; std::string fmt;
        CHECK(modfmt::parse_tex_patch_name("data00000100_t_16x16_DXT1_m1.dds", off, w, hh, fmt, mips) && off == 0x100 && w == 16 && hh == 16 && fmt == "DXT1" && mips == 1);
        CHECK(modfmt::parse_tex_patch_name("00ABCDEF_body_512x256_dxt5_m10.DDS", off, w, hh, fmt, mips) && off == 0xABCDEF && w == 512 && hh == 256 && fmt == "DXT5" && mips == 10);
        CHECK(!modfmt::parse_tex_patch_name("data00000100_16x16_DXT2_m1.dds", off, w, hh, fmt, mips));
        CHECK(!modfmt::parse_tex_patch_name("data00000100_16x16_DXT1_m1.png", off, w, hh, fmt, mips));
        CHECK(!modfmt::parse_tex_patch_name("nooffset_t_16x16_DXT1_m1.dds", off, w, hh, fmt, mips));
        int idx; uint32_t ab, co; bool ch;
        CHECK(modfmt::parse_xpps_patch_name("file_3_0000AB00.bin", idx, ab, ch, co) && idx == 3 && ab == 0xAB00 && !ch);
        CHECK(modfmt::parse_xpps_patch_name("FILE_12_0000ab00_offset_00000010.bin", idx, ab, ch, co) && idx == 12 && ch && co == 0x10);
        CHECK(!modfmt::parse_xpps_patch_name("file_3_0000AB0.bin", idx, ab, ch, co));
        CHECK(!modfmt::parse_xpps_patch_name("file_3_0000AB00_offset_1.bin", idx, ab, ch, co));
        CHECK(!modfmt::parse_xpps_patch_name("file_x_0000AB00.bin", idx, ab, ch, co));
    }
    {
        /* mod A (plain, mod.ini) and B (mod.json): textures, shaders, patches, loose files, a clash of each kind */
        write(mods + "/KitA/mod.ini", "name = Kit A\n");
        write(mods + "/KitA/textures/0123456789abcdef_8x8.png", "p");
        write(mods + "/KitA/textures/00000000000000aa.dds", "d");
        write(mods + "/KitA/textures/notes.txt", "ignored");
        write(mods + "/KitA/shaders/ps_5436b45c32b0505f.patch", "@@ find\n");
        write(mods + "/KitA/files/movies/x.bik", "A");
        write(mods + "/KitA/patches/a.ini", "[one]\nbe32 0x00A00000 = 1\n[bad]\nbe32 0x00020000 = 1\n[broken]\nbe32 zz = 1\n");
        write(mods + "/KitB/mod.json", "{\"game\":\"inf2\",\"name\":\"Kit B\"}");
        write(mods + "/KitB/textures/0123456789abcdef.png", "p2");
        write(mods + "/KitB/shaders/ps_5436b45c32b0505f.hlsl", "x");
        write(mods + "/KitB/files/movies/x.bik", "B");
        write(mods + "/KitB/files/cole.xpps", "X");
        write(mods + "/KitB/patches/b.ini", "[two]\nbe8 0x00A00002 = 1\n");
        write(mods + "/KitC/mod.json", "{\"game\":\"inf2\"}");
        write(mods + "/KitC/files/cole.xpps", "Y");
        write(mods + "/KitC/files/texture_patches/z.xpps/data00000100_t_16x16_DXT1_m1.dds", "t");
        write(mods + "/KitD/mod.json", "{\"game\":\"inf2\"}");
        write(mods + "/KitD/files/texture_patches/z.xpps/data00000100_t_16x16_DXT1_m1.dds", "t");
        write(mods + "/KitD/files/xpps_patches/z.xpps/file_1_00000200_offset_00000000.bin", std::string(16, 'a'));
        write(mods + "/KitE/mod.json", "{\"game\":\"inf2\"}");
        write(mods + "/KitE/files/xpps_patches/z.xpps/file_1_00000200_offset_00000008.bin", std::string(16, 'b'));
        port_settings k;
        port_settings_defaults(&k);
        snprintf(k.mods_on, sizeof k.mods_on, "KitA,KitB,KitC,KitD,KitE");
        port_mod_opt_set(modfmt::section_of("KitA").c_str(), "pick", "");

        modfmt::Info ia;
        CHECK(!modfmt::read_info(mods, "KitA", ia));
        modfmt::SdkCounts sc = modfmt::sdk_counts(mods, ia, false);
        CHECK(sc.textures == 2 && sc.shaders == 1 && sc.patches == 1 && sc.patches_bad == 2 && sc.loose == 1);

        const std::vector<modfmt::Use> uses = modfmt::enabled_uses(&k);
        CHECK(uses.size() == 5 && uses[0].dir == "KitA" && uses[0].name == "Kit A" && uses[1].name == "Kit B");
        CHECK(uses[0].tex_dirs.size() == 1 && uses[0].files_dir == mods + "/KitA/files" && uses[1].files_dir == mods + "/KitB/files");

        /* env: the player's folders first, then the mods' in reverse load order; shaders go before the remaster's */
        std::string tv = modfmt::kit_env_value({ "user/texpack" }, uses, false);
        CHECK(tv == "user/texpack|" + mods + "/KitB/textures|" + mods + "/KitA/textures");
        std::string sv = modfmt::kit_env_value({ "user/shaders", "/x/mods/remaster/shaders" }, uses, true);
        CHECK(sv == "user/shaders|" + mods + "/KitB/shaders|" + mods + "/KitA/shaders|/x/mods/remaster/shaders");
        CHECK(modfmt::kit_env_value({}, uses, false) == mods + "/KitB/textures|" + mods + "/KitA/textures");
        CHECK(modfmt::kit_env_value({ mods + "/KitA/textures" }, uses, false) == mods + "/KitA/textures|" + mods + "/KitB/textures");   /* no duplicates */

        const std::vector<modfmt::Conflict> cf = modfmt::conflicts(&k);
        auto has = [&](const char* kind, const char* what, const char* winner) {
            for (const modfmt::Conflict& c : cf)
                if (c.kind == kind && c.what.find(what) != std::string::npos && c.winner == winner) return true;
            return false;
        };
        CHECK(has("texture", "0123456789abcdef", "Kit B"));
        CHECK(has("shader", "ps_5436b45c32b0505f", "Kit B"));
        CHECK(has("file", "movies/x.bik", "Kit B"));
        CHECK(has("file", "cole.xpps", "KitC"));
        CHECK(has("texture patch", "z.xpps@0x00000100", "KitD"));
        CHECK(has("xpps patch", "z.xpps packed file 1", "KitE"));                 /* bytes 0-16 and 8-24 overlap */
        CHECK(!has("texture", "00000000000000aa", "Kit B"));                       /* only one mod has it */
        for (const modfmt::Conflict& c : cf) CHECK(c.mods.size() >= 2 && c.mods.back() == c.winner);
        CHECK(!modfmt::conflict_line(cf[0]).empty());

        /* patches: overlapping bytes across mods (KitA/one 4 bytes at 0xA00000-3, KitB/two byte at 0xA00002), and the player's toggle */
        port_settings k2 = k;
        write(mods + "/KitB/patches/b.ini", "[two]\nbe8 0x00A00002 = 1\n");
        const std::vector<modfmt::Conflict> c2 = modfmt::conflicts(&k2);
        bool pc = false;
        for (const modfmt::Conflict& c : c2) if (c.kind == "patch" && c.winner == "Kit B") pc = true;
        CHECK(pc);
        modpatch::Patch two; two.id = "two";
        modpatch::set_on("KitB", two, false);                                      /* switched off: no clash, not enabled */
        bool pc2 = false;
        for (const modfmt::Conflict& c : modfmt::conflicts(&k2)) if (c.kind == "patch") pc2 = true;
        CHECK(!pc2);
        CHECK(modpatch::enabled_patches(&k2).size() == 2);                         /* KitA/one and KitA/bad (refused when the ELF is read); broken never parses */
        modpatch::set_on("KitB", two, true);

        /* the zip takes the kit's files */
        Z z;
        z.add("Kit Z/mod.json", "{\"game\":\"inf2\",\"name\":\"Kit Z\"}");
        z.add("Kit Z/patches/p.ini", "[a]\nbe8 0x00A00000 = 1\n");
        z.add("Kit Z/shaders/vs_0000000000000001.hlsl", "x");
        z.add("Kit Z/textures/0123456789abcdef.dds", "d", false);
        z.add("Kit Z/files/movies/v.bik", "b", false);
        z.add("Kit Z/tool.py", "no");
        write(zdir + "/kit.zip", z.finish());
        const modfmt::ZipResult kz = modfmt::zip_check(zdir + "/kit.zip");
        CHECK(!kz.ok && kz.err.find("program") != std::string::npos);              /* a script anywhere refuses the zip */
        Z z2;
        z2.add("Kit Z/mod.json", "{\"game\":\"inf2\",\"name\":\"Kit Z\"}");
        z2.add("Kit Z/patches/p.ini", "[a]\nbe8 0x00A00000 = 1\n");
        z2.add("Kit Z/shaders/vs_0000000000000001.hlsl", "x");
        z2.add("Kit Z/textures/0123456789abcdef.dds", "d", false);
        z2.add("Kit Z/files/movies/v.bik", "b", false);
        write(zdir + "/kit2.zip", z2.finish());
        const modfmt::ZipResult kz2 = modfmt::zip_check(zdir + "/kit2.zip");
        CHECK(kz2.ok && kz2.files == 5 && kz2.left_out == 0);
    }

    fs::remove_all(root);
    printf(fails ? "modfmt_test: %d FAILED\n" : "modfmt_test: all passed\n", fails);
    return fails ? 1 : 0;
}
