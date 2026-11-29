/* modpatch.cpp: the patch text (every write type, guards, apply modes, every
 * error that refuses a whole patch), the segment rule (code segment refused,
 * rodata opt-in, outside main memory refused), the ELF segment table, and
 * applying against a fake memory (guards before writes, byte order).
 *   c++ -std=c++17 -I.. ../modpatch.cpp ../settings.cpp modpatch_test.cpp -o /tmp/mpt && /tmp/mpt */
#include "modpatch.h"
#include "settings.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <unistd.h>

extern "C" { uint8_t* vm_base = nullptr; uint32_t ppu_vm_size = 0; }
namespace fs = std::filesystem;
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

struct Fake : modpatch::Mem {
    std::map<uint32_t, uint8_t> m;
    bool read(uint32_t a, uint8_t* o, size_t n) override { for (size_t i = 0; i < n; i++) { auto it = m.find(a + (uint32_t)i); o[i] = it == m.end() ? 0 : it->second; } return true; }
    bool write(uint32_t a, const uint8_t* in, size_t n) override { for (size_t i = 0; i < n; i++) m[a + (uint32_t)i] = in[i]; return true; }
    void set(uint32_t a, std::initializer_list<uint8_t> v) { uint32_t x = a; for (uint8_t b : v) m[x++] = b; }
};
static std::vector<uint8_t> B(std::initializer_list<uint8_t> v) { return std::vector<uint8_t>(v); }

int main()
{
    using namespace modpatch;
    std::vector<std::string> notes;

    /* every write type, big-endian images */
    std::vector<Patch> v = parse_text(
        "; a comment\n# another\n"
        "[All]\nname = All types\ndescription = x ; y\nauthor = me\ndefault = off\napply = frame\n"
        "be8 0x00A00000 = 255\nbe8 A00001 = -1\nbe16 0xA00002 = 0x1234\nbe32 0xA00004 = 0xDEADBEEF\nbe32 0xA00008 = -2\n"
        "be64 0xA0000C = 0x0102030405060708\nbef32 0xA00014 = 1.5\nbef64 0xA00018 = -2.25\nbytes 0xA00020 = 01 0x02 0304 ff  ; tail\n"
        "expect be32 0xA00004 = 0\n",
        "t.ini", &notes);
    CHECK(v.size() == 1 && v[0].err.empty() && notes.empty());
    const Patch& a = v[0];
    CHECK(a.id == "All" && a.name == "All types" && a.description == "x ; y" && a.author == "me" && !a.def_on && a.when == FRAME);
    CHECK(a.writes.size() == 9 && a.guards.size() == 1);
    CHECK(a.writes[0].bytes == B({ 0xFF }) && a.writes[1].bytes == B({ 0xFF }) && a.writes[1].addr == 0xA00001);
    CHECK(a.writes[2].bytes == B({ 0x12, 0x34 }));
    CHECK(a.writes[3].bytes == B({ 0xDE, 0xAD, 0xBE, 0xEF }));
    CHECK(a.writes[4].bytes == B({ 0xFF, 0xFF, 0xFF, 0xFE }));
    CHECK(a.writes[5].bytes == B({ 1, 2, 3, 4, 5, 6, 7, 8 }));
    CHECK(a.writes[6].bytes == B({ 0x3F, 0xC0, 0, 0 }));                          /* 1.5f */
    CHECK(a.writes[7].bytes == B({ 0xC0, 0x02, 0, 0, 0, 0, 0, 0 }));              /* -2.25 */
    CHECK(a.writes[8].bytes == B({ 1, 2, 3, 4, 0xFF }));
    CHECK(describe(a.writes[3]) == "be32 0x00A00004 = DE AD BE EF");

    /* apply modes */
    v = parse_text("[l]\nbe8 0xA00000 = 1\n[f]\nbe8 0xA00000 = 1\napply = frame\n[d]\nbe8 0xA00000 = 1\napply = after 2500\n"
                   "[ro]\nbe8 0xA00000 = 1\nrodata = yes\n", "t.ini", &notes);
    CHECK(v.size() == 4 && v[0].when == LOAD && v[1].when == FRAME && v[2].when == AFTER && v[2].delay_ms == 2500 && v[3].rodata);
    CHECK(v[0].def_on);

    /* a problem inside a patch refuses the whole patch; the others stand */
    struct { const char* text; const char* needle; } bad[] = {
        { "[p]\nbe8 0xA00000 = 256\n", "does not fit" },
        { "[p]\nbe8 0xA00000 = -129\n", "does not fit" },
        { "[p]\nbe16 0xA00000 = 65536\n", "does not fit" },
        { "[p]\nbe32 0xA00000 = 4294967296\n", "does not fit" },
        { "[p]\nbe32 0xA00000 = abc\n", "not a number" },
        { "[p]\nbe32 zz = 1\n", "unknown line" },
        { "[p]\nbe32 0x1FFFFFFFF = 1\n", "unknown line" },                     /* 9 hex digits */
        { "[p]\nbe24 0xA00000 = 1\n", "unknown line" },
        { "[p]\nbef32 0xA00000 = 1e99\n", "too big" },
        { "[p]\nbef32 0xA00000 = inf\n", "finite" },
        { "[p]\nbytes 0xA00000 = 1\n", "pairs" },
        { "[p]\nbytes 0xA00000 = zz\n", "hex" },
        { "[p]\nappy = frame\nbe8 0xA00000 = 1\n", "unknown key" },
        { "[p]\napply = sometimes\nbe8 0xA00000 = 1\n", "apply" },
        { "[p]\napply = after 999999\nbe8 0xA00000 = 1\n", "after" },
        { "[p]\ndefault = maybe\nbe8 0xA00000 = 1\n", "default" },
        { "[p]\nname = no writes\n", "no writes" },
        { "[bad id]\nbe8 0xA00000 = 1\n", "section" },
        { "[]\nbe8 0xA00000 = 1\n", "section" },
        { "[p]\nthis is not a line\nbe8 0xA00000 = 1\n", "key = value" },
    };
    for (auto& b : bad) {
        notes.clear();
        std::vector<Patch> r = parse_text(std::string(b.text) + "[ok]\nbe8 0xA00001 = 1\n", "t.ini", &notes);
        if (r.size() != 2 || r[0].err.find(b.needle) == std::string::npos || !r[1].err.empty() || notes.empty()) {
            printf("FAIL parse: %s -> '%s'\n", b.text, r.empty() ? "" : r[0].err.c_str());
            fails++;
        }
    }
    notes.clear();
    v = parse_text("[a]\nbe8 0xA00000 = 1\n[A]\nbe8 0xA00000 = 1\n", "t.ini", &notes);
    CHECK(v.size() == 2 && v[0].err.empty() && v[1].err.find("two patches") != std::string::npos);
    notes.clear();
    v = parse_text("be8 0xA00000 = 1\n[a]\nbe8 0xA00000 = 1\n", "t.ini", &notes);   /* a line before any [patch] is noted and ignored */
    CHECK(v.size() == 1 && v[0].err.empty() && notes.size() == 1);
    v = parse_text("\xEF\xBB\xBF[a]\r\nbe8 0xA00000 = 1\r\n", "t.ini", nullptr);   /* BOM and CRLF */
    CHECK(v.size() == 1 && v[0].err.empty());

    /* where a patch may write */
    const Layout L = default_layout();
    auto one = [&](const char* line, bool rodata = false) {
        Patch p = parse_text(std::string("[p]\n") + line + "\n" + (rodata ? "rodata = yes\n" : ""), "t.ini", nullptr)[0];
        return check(p, L);
    };
    CHECK(one("be32 0x00A00000 = 1") == "");                                       /* data/heap past the code */
    CHECK(one("be32 0x008D0000 = 1") == "");                                       /* the data segment's first word */
    CHECK(one("be8 0x00C00000 = 1") == "");                                        /* heap */
    CHECK(one("be32 0x00010000 = 1").find("executable segment") != std::string::npos);
    CHECK(one("be32 0x006F0000 = 1").find("executable segment") != std::string::npos);
    CHECK(one("be32 0x008C96E4 = 1").find("executable segment") != std::string::npos);   /* last word of the segment */
    CHECK(one("be64 0x008C96E4 = 1").find("executable segment") != std::string::npos);   /* straddles its end */
    CHECK(one("be32 0x008C96E8 = 1") == "");                                       /* the first word after it */
    CHECK(one("be32 0x006F0000 = 1", true) == "");                                 /* rodata = yes lets it through */
    CHECK(one("be8 0x0000FFFF = 1").find("outside main memory") != std::string::npos);
    CHECK(one("be8 0x00000000 = 1").find("outside main memory") != std::string::npos);
    CHECK(one("be8 0x10000000 = 1").find("outside main memory") != std::string::npos);
    CHECK(one("be32 0x0FFFFFFE = 1").find("outside main memory") != std::string::npos);  /* straddles the top */
    CHECK(one("be8 0xD0000000 = 1").find("outside main memory") != std::string::npos);
    CHECK(one("be8 0x00A00000 = 1\nexpect be8 0x20000000 = 0").find("guard") != std::string::npos);
    {
        Patch p = parse_text("[p]\nbe32 0x00A00000 = 1\nbe32 0x00020000 = 2\n", "t.ini", nullptr)[0];
        CHECK(first_in_exec(p, L) && first_in_exec(p, L)->addr == 0x20000);
    }

    /* the ELF's segment table: a synthetic ELF64 big-endian, then the real one when it is there */
    char dir[] = "/tmp/modpatch_test.XXXXXX";
    if (!mkdtemp(dir)) return 2;
    {
        std::string e(64 + 3 * 56, '\0');
        auto p64 = [&](size_t at, uint64_t x) { for (int i = 0; i < 8; i++) e[at + (size_t)i] = (char)(x >> (8 * (7 - i))); };
        auto p32 = [&](size_t at, uint32_t x) { for (int i = 0; i < 4; i++) e[at + (size_t)i] = (char)(x >> (8 * (3 - i))); };
        auto p16 = [&](size_t at, unsigned x) { e[at] = (char)(x >> 8); e[at + 1] = (char)x; };
        memcpy(&e[0], "\x7f" "ELF", 4); e[4] = 2; e[5] = 2;
        p64(0x20, 64); p16(0x36, 56); p16(0x38, 3);
        auto ph = [&](int i, uint32_t type, uint32_t flags, uint64_t vaddr, uint64_t memsz) {
            const size_t o = 64 + (size_t)i * 56;
            p32(o, type); p32(o + 4, flags); p64(o + 16, vaddr); p64(o + 40, memsz);
        };
        ph(0, 1, 5, 0x10000, 0x1000);       /* R E */
        ph(1, 1, 6, 0x20000, 0x2000);       /* RW */
        ph(2, 4, 4, 0x30000, 0x100);        /* not a PT_LOAD */
        const std::string f = std::string(dir) + "/t.elf";
        FILE* fp = fopen(f.c_str(), "wb"); fwrite(e.data(), 1, e.size(), fp); fclose(fp);
        Layout l; std::string err;
        CHECK(read_elf_layout(f, l, &err) && l.from_elf && l.segs.size() == 2);
        CHECK(l.segs[0].addr == 0x10000 && l.segs[0].size == 0x1000 && l.segs[0].exec && !l.segs[1].exec && l.segs[1].addr == 0x20000);
        Patch p = parse_text("[p]\nbe8 0x00010800 = 1\n", "t.ini", nullptr)[0];
        CHECK(check(p, l).find("executable") != std::string::npos);
        p = parse_text("[p]\nbe8 0x00020800 = 1\n", "t.ini", nullptr)[0];
        CHECK(check(p, l) == "");
        CHECK(!read_elf_layout(std::string(dir) + "/missing.elf", l, &err));
        fp = fopen((std::string(dir) + "/junk").c_str(), "wb"); fputs("not an elf at all, nope, nope, nope, nope, nope, nope, nope, nope, nope", fp); fclose(fp);
        CHECK(!read_elf_layout(std::string(dir) + "/junk", l, &err));
    }
    {
        Layout real; std::string err;
        const char* env = getenv("PS3_TEST_ELF");
        const std::string path = env ? env : "../EBOOT.elf";
        if (read_elf_layout(path, real, &err)) {
            const Layout d = default_layout();
            bool same = false;
            for (const Seg& s : real.segs) if (s.exec && s.addr == d.segs[0].addr && s.size == d.segs[0].size) same = true;
            CHECK(same);                                                            /* default_layout() is this game's table */
            bool data = false;
            for (const Seg& s : real.segs) if (!s.exec && s.addr == d.segs[1].addr && s.size == d.segs[1].size) data = true;
            CHECK(data);
            printf("modpatch_test: checked the real ELF %s\n", path.c_str());
        } else printf("modpatch_test: no real ELF at %s (skipped)\n", path.c_str());
    }

    /* applying: guards are read before any write, a failed guard writes nothing */
    {
        Fake m;
        m.set(0xA00000, { 0x3F, 0x00, 0x00, 0x00 });
        Patch p = parse_text("[p]\nexpect be32 0xA00000 = 0x3F000000\nbef32 0xA00000 = 2.0\nbe8 0xA00010 = 7\n", "t.ini", nullptr)[0];
        std::string why; std::vector<uint8_t> was;
        CHECK(apply_patch(p, m, &why, &was) == APPLIED && was == B({ 0x3F, 0, 0, 0 }));
        CHECK(m.m[0xA00000] == 0x40 && m.m[0xA00001] == 0 && m.m[0xA00010] == 7);   /* 2.0f = 40 00 00 00 */
        Fake m2;
        m2.set(0xA00000, { 1, 2, 3, 4 });
        CHECK(apply_patch(p, m2, &why) == GUARD_FAILED && why.find("0x00A00000") != std::string::npos && why.find("01 02 03 04") != std::string::npos);
        CHECK(m2.m[0xA00010] == 0 && m2.m[0xA00000] == 1);                           /* nothing written */
        /* two guards: every one must hold */
        Patch q = parse_text("[q]\nexpect be8 0xA00000 = 1\nexpect be8 0xA00001 = 9\nbe8 0xA00010 = 7\n", "t.ini", nullptr)[0];
        CHECK(apply_patch(q, m2, &why) == GUARD_FAILED);
        m2.set(0xA00001, { 9 });
        CHECK(apply_patch(q, m2, &why) == APPLIED && m2.m[0xA00010] == 7);
    }

    /* files on disk and the player's toggles */
    {
        const std::string mods = std::string(dir) + "/mods";
        fs::create_directories(mods + "/M/patches");
        FILE* f = fopen((mods + "/M/patches/b.ini").c_str(), "wb"); fputs("[x]\nbe8 0xA00000 = 1\n[y]\nbe8 0xA00001 = 1\ndefault = off\n", f); fclose(f);
        f = fopen((mods + "/M/patches/a.ini").c_str(), "wb"); fputs("[x]\nbe8 0xA00002 = 1\n[z]\nbe8 0xA00003 = 1\n", f); fclose(f);
        f = fopen((mods + "/M/patches/notes.txt").c_str(), "wb"); fputs("[w]\nbe8 0xA00003 = 1\n", f); fclose(f);
        std::vector<Patch> ps = load_mod(mods, "M", nullptr);
        CHECK(ps.size() == 4 && ps[0].file == "a.ini" && ps[0].id == "x" && ps[1].id == "z" && ps[2].file == "b.ini");
        CHECK(!ps[2].err.empty());                                                   /* b.ini's x repeats a.ini's id */
        CHECK(ps[3].id == "y" && ps[3].err.empty() && !ps[3].def_on);
        CHECK(is_on("M", ps[0]) && !is_on("M", ps[3]));
        set_on("M", ps[3], true); set_on("M", ps[0], false);
        CHECK(!is_on("M", ps[0]) && is_on("M", ps[3]));
        CHECK(load_mod(mods, "Nope", nullptr).empty());
    }

    fs::remove_all(dir);
    printf(fails ? "modpatch_test: %d FAILED\n" : "modpatch_test: all passed\n", fails);
    return fails ? 1 : 0;
}
