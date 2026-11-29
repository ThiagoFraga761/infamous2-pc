/* Data patches for mods -- see modpatch.h and docs/MODDING.md. */
#include "modpatch.h"
#include "settings.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cerrno>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>

extern "C" {
extern uint8_t* vm_base;
extern uint32_t ppu_vm_size;
}

namespace fs = std::filesystem;

namespace modpatch {

/* ---- small helpers ---- */
static std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
static std::string lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
static std::string hex32(uint32_t v) { char b[16]; snprintf(b, sizeof b, "0x%08X", v); return b; }
static std::string hexbytes(const std::vector<uint8_t>& v, size_t max = 16)
{
    std::string o;
    char b[4];
    for (size_t i = 0; i < v.size() && i < max; i++) { snprintf(b, sizeof b, "%02X", v[i]); o += (i ? " " : "") + std::string(b); }
    if (v.size() > max) o += " ...";
    return o;
}

const char* op_name(Op op)
{
    switch (op) {
        case BE8: return "be8"; case BE16: return "be16"; case BE32: return "be32"; case BE64: return "be64";
        case BEF32: return "bef32"; case BEF64: return "bef64"; case BYTES: return "bytes";
    }
    return "?";
}
std::string describe(const Write& w) { return std::string(op_name(w.op)) + " " + hex32(w.addr) + " = " + hexbytes(w.bytes); }

/* ---- value parsing ---- */
/* An integer: optional '-', then 0x.. hex or decimal; the whole text, no overflow past 64 bits. */
static bool parse_int(const std::string& t, bool& neg, uint64_t& mag)
{
    size_t i = 0;
    neg = false;
    if (i < t.size() && t[i] == '-') { neg = true; i++; }
    else if (i < t.size() && t[i] == '+') i++;
    if (i >= t.size()) return false;
    int base = 10;
    if (t.size() - i > 2 && t[i] == '0' && (t[i + 1] == 'x' || t[i + 1] == 'X')) { base = 16; i += 2; }
    mag = 0;
    for (; i < t.size(); i++) {
        const char c = t[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (base == 16 && c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        if (d >= base) return false;
        if (mag > (UINT64_MAX - (uint64_t)d) / (uint64_t)base) return false;
        mag = mag * (uint64_t)base + (uint64_t)d;
    }
    return true;
}
static bool parse_addr(const std::string& t, uint32_t& a)
{
    std::string s = t;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s = s.substr(2);
    if (s.empty() || s.size() > 8) return false;
    uint32_t v = 0;
    for (char c : s) {
        if (!isxdigit((unsigned char)c)) return false;
        v = v * 16 + (uint32_t)(isdigit((unsigned char)c) ? c - '0' : tolower((unsigned char)c) - 'a' + 10);
    }
    a = v;
    return true;
}
/* An integer that fits `nbytes` as signed or unsigned, as its big-endian image. */
static bool int_image(const std::string& t, int nbytes, std::vector<uint8_t>& out, std::string& why)
{
    bool neg; uint64_t mag;
    if (!parse_int(t, neg, mag)) { why = "\"" + t + "\" is not a number (decimal, or 0x.. hex)"; return false; }
    const int bits = nbytes * 8;
    uint64_t v;
    if (neg) {
        const uint64_t lim = bits == 64 ? (1ull << 63) : (1ull << (bits - 1));
        if (mag > lim) { why = t + " does not fit in " + std::to_string(nbytes) + " byte(s)"; return false; }
        v = (uint64_t)0 - mag;
    } else {
        if (bits < 64 && mag >= (1ull << bits)) { why = t + " does not fit in " + std::to_string(nbytes) + " byte(s)"; return false; }
        v = mag;
    }
    out.assign((size_t)nbytes, 0);
    for (int i = 0; i < nbytes; i++) out[(size_t)i] = (uint8_t)(v >> (8 * (nbytes - 1 - i)));
    return true;
}
static bool float_image(const std::string& t, bool dbl, std::vector<uint8_t>& out, std::string& why)
{
    char* e = nullptr;
    errno = 0;
    const double d = strtod(t.c_str(), &e);
    if (t.empty() || e == t.c_str() || *e || !std::isfinite(d)) { why = "\"" + t + "\" is not a finite number"; return false; }
    if (dbl) {
        uint64_t u; memcpy(&u, &d, 8);
        out.assign(8, 0);
        for (int i = 0; i < 8; i++) out[(size_t)i] = (uint8_t)(u >> (8 * (7 - i)));
    } else {
        if (fabs(d) > (double)FLT_MAX) { why = t + " is too big for a 32-bit float"; return false; }
        const float f = (float)d;
        uint32_t u; memcpy(&u, &f, 4);
        out.assign(4, 0);
        for (int i = 0; i < 4; i++) out[(size_t)i] = (uint8_t)(u >> (8 * (3 - i)));
    }
    return true;
}
static bool bytes_image(const std::string& t, std::vector<uint8_t>& out, std::string& why)
{
    out.clear();
    size_t p = 0;
    while (p < t.size()) {
        while (p < t.size() && isspace((unsigned char)t[p])) p++;
        size_t q = p;
        while (q < t.size() && !isspace((unsigned char)t[q])) q++;
        if (q == p) break;
        std::string tok = t.substr(p, q - p);
        p = q;
        if (tok.size() > 2 && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) tok = tok.substr(2);
        if (tok.empty() || tok.size() % 2) { why = "bytes come in pairs of hex digits (\"" + tok + "\")"; return false; }
        for (size_t i = 0; i < tok.size(); i += 2) {
            if (!isxdigit((unsigned char)tok[i]) || !isxdigit((unsigned char)tok[i + 1])) { why = "\"" + tok + "\" is not hex"; return false; }
            out.push_back((uint8_t)strtoul(tok.substr(i, 2).c_str(), nullptr, 16));
            if (out.size() > kMaxBytesOp) { why = "more than " + std::to_string(kMaxBytesOp) + " bytes in one line"; return false; }
        }
    }
    if (out.empty()) { why = "no bytes"; return false; }
    return true;
}
static bool value_image(Op op, const std::string& t, std::vector<uint8_t>& out, std::string& why)
{
    switch (op) {
        case BE8: return int_image(t, 1, out, why);
        case BE16: return int_image(t, 2, out, why);
        case BE32: return int_image(t, 4, out, why);
        case BE64: return int_image(t, 8, out, why);
        case BEF32: return float_image(t, false, out, why);
        case BEF64: return float_image(t, true, out, why);
        case BYTES: return bytes_image(t, out, why);
    }
    return false;
}
static bool op_from(const std::string& s, Op& op)
{
    static const struct { const char* n; Op o; } k[] = { { "be8", BE8 }, { "be16", BE16 }, { "be32", BE32 }, { "be64", BE64 },
                                                         { "bef32", BEF32 }, { "bef64", BEF64 }, { "bytes", BYTES } };
    for (auto& e : k) if (s == e.n) { op = e.o; return true; }
    return false;
}
static bool yes(const std::string& v, bool& out)
{
    const std::string s = lower(v);
    if (s == "yes" || s == "on" || s == "true" || s == "1") { out = true; return true; }
    if (s == "no" || s == "off" || s == "false" || s == "0") { out = false; return true; }
    return false;
}
static bool id_ok(const std::string& s)
{
    if (s.empty() || s.size() > 64) return false;
    for (char c : s) if (!(isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.')) return false;
    return true;
}

/* ---- the text ---- */
std::vector<Patch> parse_text(const std::string& text, const std::string& file, std::vector<std::string>* notes)
{
    std::vector<Patch> out;
    std::set<std::string> ids;
    Patch* cur = nullptr;
    auto note = [&](int line, const std::string& m) { if (notes) notes->push_back(file + ":" + std::to_string(line) + ": " + m); };
    auto fail = [&](int line, const std::string& m) {
        if (cur && cur->err.empty()) cur->err = "line " + std::to_string(line) + ": " + m;
        note(line, m);
    };
    int ln = 0;
    size_t pos = 0;
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) pos = 3;
    while (pos <= text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        pos = e + 1;
        ln++;
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            const size_t c = line.find(']');
            const std::string id = c == std::string::npos ? std::string() : trim(line.substr(1, c - 1));
            if (out.size() >= kMaxPatches) { note(ln, "too many patches in one file (the limit is " + std::to_string(kMaxPatches) + ")"); break; }
            out.emplace_back();
            cur = &out.back();
            cur->file = file; cur->line = ln; cur->id = id; cur->name = id;
            if (!id_ok(id)) fail(ln, "a [section] names a patch: letters, digits, _ - . only, up to 64 (\"" + id + "\")");
            else if (!ids.insert(lower(id)).second) fail(ln, "two patches named " + id + " in this file");
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) { fail(ln, "not a `key = value` line: " + line.substr(0, 40)); continue; }
        if (!cur) { note(ln, "a line outside any [patch]: ignored"); continue; }
        std::string key = lower(trim(line.substr(0, eq))), val = trim(line.substr(eq + 1));
        std::vector<std::string> kt;
        for (size_t p = 0; p < key.size();) {
            while (p < key.size() && isspace((unsigned char)key[p])) p++;
            size_t q = p;
            while (q < key.size() && !isspace((unsigned char)key[q])) q++;
            if (q > p) kt.push_back(key.substr(p, q - p));
            p = q;
        }
        if (kt.empty()) { fail(ln, "no key before ="); continue; }
        /* an inline comment ("; ..." after a space) on everything but the text keys */
        const bool text_key = kt.size() == 1 && (kt[0] == "name" || kt[0] == "description" || kt[0] == "note" || kt[0] == "author");
        if (!text_key) {
            for (size_t i = 0; i < val.size(); i++)
                if ((val[i] == ';' || val[i] == '#') && i > 0 && isspace((unsigned char)val[i - 1])) { val = trim(val.substr(0, i)); break; }
        }
        if (kt.size() == 1) {
            const std::string& k = kt[0];
            bool b;
            if (k == "name") { cur->name = val.empty() ? cur->id : val.substr(0, 96); }
            else if (k == "description" || k == "note") cur->description = val.substr(0, 400);
            else if (k == "author") cur->author = val.substr(0, 64);
            else if (k == "default") { if (yes(val, b)) cur->def_on = b; else fail(ln, "default is on or off"); }
            else if (k == "rodata") { if (yes(val, b)) cur->rodata = b; else fail(ln, "rodata is yes or no"); }
            else if (k == "game") { /* informational: which game/version the addresses are for */ }
            else if (k == "apply") {
                const std::string v = lower(val);
                if (v == "load") cur->when = LOAD;
                else if (v == "frame") cur->when = FRAME;
                else if (v.compare(0, 6, "after ") == 0 || v.compare(0, 6, "after\t") == 0) {
                    bool neg; uint64_t ms;
                    if (!parse_int(trim(v.substr(6)), neg, ms) || neg || ms > 600000) fail(ln, "apply = after <milliseconds, 0-600000>");
                    else { cur->when = AFTER; cur->delay_ms = (uint32_t)ms; }
                } else fail(ln, "apply is load, frame or after <ms>");
            }
            else fail(ln, "unknown key \"" + k + "\"");
            continue;
        }
        const bool guard = kt[0] == "expect";
        const size_t o = guard ? 1 : 0;
        Op op;
        uint32_t addr;
        if (kt.size() != o + 2 || !op_from(kt[o], op) || !parse_addr(kt[o + 1], addr)) {
            fail(ln, "unknown line \"" + key + "\" (a write is `be32 0xADDRESS = value`; a guard is `expect be32 0xADDRESS = value`)");
            continue;
        }
        std::vector<uint8_t> img;
        std::string why;
        if (!value_image(op, val, img, why)) { fail(ln, why); continue; }
        if (guard) {
            if (cur->guards.size() >= kMaxWrites) { fail(ln, "too many guards"); continue; }
            Guard g; g.addr = addr; g.bytes = img; g.line = ln;
            cur->guards.push_back(g);
        } else {
            if (cur->writes.size() >= kMaxWrites) { fail(ln, "too many writes in one patch"); continue; }
            Write w; w.op = op; w.addr = addr; w.bytes = img; w.line = ln;
            cur->writes.push_back(w);
        }
    }
    for (Patch& p : out)
        if (p.err.empty() && p.writes.empty()) { p.err = "no writes"; note(p.line, "[" + p.id + "] has no writes"); }
    return out;
}

std::vector<Patch> load_mod(const std::string& mods_dir, const std::string& dir, std::vector<std::string>* notes)
{
    std::vector<Patch> all;
    const fs::path pd = fs::path(mods_dir) / dir / "patches";
    std::error_code ec;
    if (fs::is_symlink(pd, ec) || !fs::is_directory(pd, ec)) return all;
    std::vector<std::string> names;
    for (fs::directory_iterator it(pd, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_symlink(e2) || !it->is_regular_file(e2)) continue;
        const std::string n = it->path().filename().string();
        if (n.size() > 4 && lower(n.substr(n.size() - 4)) == ".ini" && n[0] != '.') names.push_back(n);
    }
    std::sort(names.begin(), names.end());
    if (names.size() > 32) names.resize(32);
    std::set<std::string> ids;
    for (const std::string& n : names) {
        FILE* f = fopen((pd / n).string().c_str(), "rb");
        if (!f) continue;
        std::string t;
        char b[8192];
        size_t r;
        bool big = false;
        while ((r = fread(b, 1, sizeof b, f)) > 0) { t.append(b, r); if (t.size() > kMaxFileBytes) { big = true; break; } }
        fclose(f);
        if (big) { if (notes) notes->push_back(n + ": over 1 MB, not read"); continue; }
        for (Patch& p : parse_text(t, n, notes)) {
            if (p.err.empty() && !ids.insert(lower(p.id)).second) p.err = "another patch of this mod already has the id " + p.id;
            all.push_back(std::move(p));
        }
    }
    return all;
}

/* ---- where a patch may write ---- */
static uint64_t rd_be(const uint8_t* p, int n) { uint64_t v = 0; for (int i = 0; i < n; i++) v = (v << 8) | p[i]; return v; }

bool read_elf_layout(const std::string& path, Layout& out, std::string* err)
{
    auto no = [&](const char* w) { if (err) *err = w; return false; };
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return no("cannot open the ELF");
    uint8_t h[64];
    if (fread(h, 1, 64, f) != 64 || memcmp(h, "\x7f" "ELF", 4) || h[4] != 2 || h[5] != 2) { fclose(f); return no("not a big-endian ELF64"); }
    const uint64_t phoff = rd_be(h + 0x20, 8);
    const unsigned phentsize = (unsigned)rd_be(h + 0x36, 2), phnum = (unsigned)rd_be(h + 0x38, 2);
    if (phentsize < 56 || phnum == 0 || phnum > 64 || phoff > (1ull << 32)) { fclose(f); return no("odd program header table"); }
    out.segs.clear();
    for (unsigned i = 0; i < phnum; i++) {
        uint8_t ph[64];
        if (fseek(f, (long)(phoff + (uint64_t)i * phentsize), SEEK_SET) != 0 || fread(ph, 1, 56, f) != 56) { fclose(f); return no("short program header table"); }
        const uint32_t type = (uint32_t)rd_be(ph, 4), flags = (uint32_t)rd_be(ph + 4, 4);
        const uint64_t vaddr = rd_be(ph + 16, 8), memsz = rd_be(ph + 40, 8);
        if (type != 1 || memsz == 0 || vaddr + memsz > 0x100000000ull) continue;
        Seg s; s.addr = (uint32_t)vaddr; s.size = (uint32_t)memsz; s.exec = (flags & 1) != 0;
        out.segs.push_back(s);
    }
    fclose(f);
    if (out.segs.empty()) return no("no loadable segment");
    out.from_elf = true;
    return true;
}

Layout default_layout()
{
    Layout l;
    l.segs.push_back({ 0x00010000u, 0x008B96E8u, true });    /* code (and read-only data) */
    l.segs.push_back({ 0x008D0000u, 0x0025DF88u, false });   /* data, bss */
    return l;
}

static bool overlaps(uint32_t a, uint32_t alen, uint32_t b, uint32_t blen)
{
    return (uint64_t)a < (uint64_t)b + blen && (uint64_t)b < (uint64_t)a + alen;
}
const Write* first_in_exec(const Patch& p, const Layout& l)
{
    for (const Write& w : p.writes)
        for (const Seg& s : l.segs)
            if (s.exec && overlaps(w.addr, (uint32_t)w.bytes.size(), s.addr, s.size)) return &w;
    return nullptr;
}
std::string check(const Patch& p, const Layout& l)
{
    auto in_mem = [](uint32_t a, size_t n) { return a >= kMemLo && (uint64_t)a + n <= kMemHi; };
    for (const Write& w : p.writes)
        if (!in_mem(w.addr, w.bytes.size()))
            return "line " + std::to_string(w.line) + ": " + hex32(w.addr) + " is outside main memory (" + hex32(kMemLo) + "-0x0FFFFFFF)";
    for (const Guard& g : p.guards)
        if (!in_mem(g.addr, g.bytes.size()))
            return "line " + std::to_string(g.line) + ": the guard at " + hex32(g.addr) + " is outside main memory";
    if (const Write* w = first_in_exec(p, l)) {
        if (!p.rodata)
            return "line " + std::to_string(w->line) + ": " + hex32(w->addr) + " is inside the executable segment; the game's code is recompiled, "
                   "so a write there changes nothing (read-only data past the code needs `rodata = yes`)";
    }
    return std::string();
}

/* ---- applying ---- */
Result apply_patch(const Patch& p, Mem& m, std::string* why, std::vector<uint8_t>* was)
{
    auto no = [&](const std::string& s) { if (why) *why = s; };
    for (const Guard& g : p.guards) {
        std::vector<uint8_t> cur(g.bytes.size());
        if (!m.read(g.addr, cur.data(), cur.size())) { no("cannot read " + hex32(g.addr)); return MEM_ERROR; }
        if (cur != g.bytes) {
            no("guard at " + hex32(g.addr) + " (line " + std::to_string(g.line) + "): found " + hexbytes(cur) + ", expected " + hexbytes(g.bytes) +
               " (another version of the game?)");
            return GUARD_FAILED;
        }
    }
    bool first = true;
    for (const Write& w : p.writes) {
        if (first && was) { was->assign(w.bytes.size(), 0); m.read(w.addr, was->data(), was->size()); }
        first = false;
        if (!m.write(w.addr, w.bytes.data(), w.bytes.size())) { no("cannot write " + hex32(w.addr)); return MEM_ERROR; }
    }
    return APPLIED;
}

/* ---- the player's choices ---- */
std::string section_of(const std::string& mod_dir) { return "mod.patches." + mod_dir; }
bool is_on(const std::string& mod_dir, const Patch& p)
{
    const char* v = port_mod_opt(section_of(mod_dir).c_str(), p.id.c_str());
    if (!v || !*v) return p.def_on;
    return v[0] != '0';
}
void set_on(const std::string& mod_dir, const Patch& p, bool on)
{
    port_mod_opt_set(section_of(mod_dir).c_str(), p.id.c_str(), on ? "1" : "0");
}

static std::vector<std::string> split_list(const std::string& list)
{
    std::vector<std::string> v;
    for (size_t p = 0; p < list.size();) {
        size_t q = list.find(',', p);
        if (q == std::string::npos) q = list.size();
        const std::string d = trim(list.substr(p, q - p));
        p = q + 1;
        if (d.empty() || d[0] == '.' || d.find('/') != std::string::npos || d.find('\\') != std::string::npos) continue;
        v.push_back(d);
    }
    return v;
}

std::vector<Enabled> enabled_patches(const port_settings* s)
{
    std::vector<Enabled> out;
    for (const std::string& d : split_list(s->mods_on)) {
        std::vector<Patch> ps = load_mod(port_mods_dir(), d, nullptr);
        for (Patch& p : ps) {
            if (!p.err.empty() || !is_on(d, p)) continue;
            Enabled e; e.mod_dir = d; e.mod_name = d; e.patch = std::move(p);
            out.push_back(std::move(e));
        }
    }
    return out;
}

/* ---- the running game ---- */
namespace {

/* Guest memory through vm_base (or the guest's own addresses when vm_base is 0). */
struct VmMem : Mem {
    static bool ready() { return vm_base != nullptr || ppu_vm_size != 0; }
    bool read(uint32_t a, uint8_t* out, size_t n) override
    {
        if (!ready()) return false;
        memcpy(out, (const void*)((uintptr_t)vm_base + a), n);
        return true;
    }
    bool write(uint32_t a, const uint8_t* in, size_t n) override
    {
        if (!ready()) return false;
        volatile uint8_t* d = (volatile uint8_t*)((uintptr_t)vm_base + a);
        /* aligned 1/2/4/8: one store, so a game thread never reads half a value */
        if (n == 1) { __atomic_store_n((uint8_t*)d, in[0], __ATOMIC_RELAXED); return true; }
        if (n == 2 && !(a & 1)) { uint16_t v; memcpy(&v, in, 2); __atomic_store_n((uint16_t*)d, v, __ATOMIC_RELAXED); return true; }
        if (n == 4 && !(a & 3)) { uint32_t v; memcpy(&v, in, 4); __atomic_store_n((uint32_t*)d, v, __ATOMIC_RELAXED); return true; }
        if (n == 8 && !(a & 7)) { uint64_t v; memcpy(&v, in, 8); __atomic_store_n((uint64_t*)d, v, __ATOMIC_RELAXED); return true; }
        memcpy((void*)d, in, n);
        return true;
    }
};

enum State { PENDING, DONE, SKIPPED, REFUSED_S };
struct Slot { Enabled e; State st = PENDING; std::string why; uint32_t applied_ms = 0; bool audited = false; };
uint32_t g_now_ms = 0;   /* ms since the worker (or on_elf_loaded) started; the audit's clock */

std::mutex g_mx;
std::vector<Slot> g_slots;
Layout g_layout;
bool g_started = false;

void log_writes(const Slot& s, const std::vector<uint8_t>& was, bool again)
{
    static int said;
    if (again || said >= 64) return;
    said++;
    const Patch& p = s.e.patch;
    fprintf(stderr, "[modpatch] %s/%s: applied %zu write(s)%s: %s%s\n", s.e.mod_dir.c_str(), p.id.c_str(), p.writes.size(),
            p.when == LOAD ? " at load" : p.when == AFTER ? (" after " + std::to_string(p.delay_ms) + " ms").c_str() : " (every frame)",
            describe(p.writes[0]).c_str(), was.empty() ? "" : (" (was " + hexbytes(was, 8) + ")").c_str());
}

/* One patch's turn: the guards once (before the first write), then the writes. */
void try_apply(Slot& s, VmMem& mem, bool& again_log)
{
    const Patch& p = s.e.patch;
    if (s.st == SKIPPED || s.st == REFUSED_S) return;
    std::vector<uint8_t> was;
    std::string why;
    const bool first = s.st == PENDING;
    if (!first) {   /* FRAME patches after the first time: the writes only */
        Patch w = p; w.guards.clear();
        apply_patch(w, mem, &why, nullptr);
        again_log = true;
        return;
    }
    const Result r = apply_patch(p, mem, &why, &was);
    again_log = false;
    if (r == APPLIED) { s.st = DONE; s.applied_ms = g_now_ms; log_writes(s, was, false); return; }
    s.st = SKIPPED; s.why = why;
    fprintf(stderr, "[modpatch] %s/%s: NOT applied: %s\n", s.e.mod_dir.c_str(), p.id.c_str(), why.c_str());
}

void worker()
{
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::now();
    VmMem mem;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        if (!VmMem::ready()) continue;
        const auto ms = (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - t0).count();
        std::lock_guard<std::mutex> lk(g_mx);
        g_now_ms = ms;
        for (Slot& s : g_slots) {
            const Patch& p = s.e.patch;
            /* One look, 10 s after a once-patch: did the game rewrite what it wrote? (then apply = frame) */
            if (s.st == DONE && !s.audited && p.when != FRAME && ms >= s.applied_ms + 10000) {
                s.audited = true;
                std::vector<uint8_t> now(p.writes[0].bytes.size());
                mem.read(p.writes[0].addr, now.data(), now.size());
                if (now == p.writes[0].bytes)
                    fprintf(stderr, "[modpatch] %s/%s: still holds %s after 10 s\n", s.e.mod_dir.c_str(), p.id.c_str(), describe(p.writes[0]).c_str());
                else
                    fprintf(stderr, "[modpatch] %s/%s: the game changed %s to %s within 10 s; use `apply = frame` to keep it\n", s.e.mod_dir.c_str(),
                            p.id.c_str(), describe(p.writes[0]).c_str(), hexbytes(now).c_str());
            }
            if (p.when == LOAD || s.st == SKIPPED || s.st == REFUSED_S) continue;
            if (p.when == AFTER) { if (s.st == PENDING && ms >= p.delay_ms) { bool a; try_apply(s, mem, a); } continue; }
            bool a;
            try_apply(s, mem, a);
        }
    }
}

}  // namespace

void configure(const port_settings* s)
{
    std::lock_guard<std::mutex> lk(g_mx);
    g_slots.clear();
    for (Enabled& e : enabled_patches(s)) { Slot sl; sl.e = std::move(e); g_slots.push_back(std::move(sl)); }
    if (g_slots.empty()) return;
    fprintf(stderr, "[modpatch] %zu data patch(es) enabled:", g_slots.size());
    for (const Slot& sl : g_slots) fprintf(stderr, " %s/%s", sl.e.mod_dir.c_str(), sl.e.patch.id.c_str());
    fprintf(stderr, "\n");
}

void on_elf_loaded(const char* elf_path)
{
    std::lock_guard<std::mutex> lk(g_mx);
    if (g_slots.empty() || g_started) return;
    std::string err;
    if (!elf_path || !read_elf_layout(elf_path, g_layout, &err)) {
        fprintf(stderr, "[modpatch] %s (%s): using the BCUS98125 01.00 segment table\n", err.empty() ? "no ELF path" : err.c_str(), elf_path ? elf_path : "-");
        g_layout = default_layout();
    }
    VmMem mem;
    bool need_thread = false;
    for (Slot& s : g_slots) {
        const Patch& p = s.e.patch;
        const std::string bad = check(p, g_layout);
        if (!bad.empty()) {
            s.st = REFUSED_S; s.why = bad;
            fprintf(stderr, "[modpatch] %s/%s: REFUSED: %s\n", s.e.mod_dir.c_str(), p.id.c_str(), bad.c_str());
            continue;
        }
        if (p.rodata && first_in_exec(p, g_layout))
            fprintf(stderr, "[modpatch] %s/%s: writes inside the executable segment (rodata = yes): only read-only data takes effect there\n",
                    s.e.mod_dir.c_str(), p.id.c_str());
        if (p.when == LOAD) { bool a; try_apply(s, mem, a); }
        need_thread = true;   /* the worker also does the 10 s audit of every once-patch */
    }
    if (need_thread) {
        g_started = true;
        std::thread(worker).detach();
    }
}

std::vector<Status> status()
{
    std::lock_guard<std::mutex> lk(g_mx);
    std::vector<Status> v;
    for (const Slot& s : g_slots) {
        Status t; t.mod = s.e.mod_dir; t.id = s.e.patch.id;
        t.state = s.st == DONE ? "applied" : s.st == PENDING ? "pending" : s.st == SKIPPED ? "not applied: " + s.why : "refused: " + s.why;
        v.push_back(t);
    }
    return v;
}

}  // namespace modpatch
