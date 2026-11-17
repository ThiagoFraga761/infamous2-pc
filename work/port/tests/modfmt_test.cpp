/* modfmt.cpp: mod.json / modular.json, the default and saved picks, the
 * folders a mod applies, the zip checks (zip-slip, programs, sizes, CRC, the
 * game named in mod.json) and the install / replace / uninstall, all on a
 * synthetic mod made here (no game data).
 *   c++ -std=c++17 -I.. ../modfmt.cpp ../settings.cpp modfmt_test.cpp -lz -o /tmp/mt && /tmp/mt */
#include "modfmt.h"
#include "settings.h"

#include <zlib.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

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

    fs::remove_all(root);
    printf(fails ? "modfmt_test: %d FAILED\n" : "modfmt_test: all passed\n", fails);
    return fails ? 1 : 0;
}
