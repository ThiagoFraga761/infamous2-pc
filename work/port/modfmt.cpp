/* Community mods in the inFAMOUS Mod Manager's format -- see modfmt.h.
 *
 * ADAPTED from SamiEnazi/infamous2-port (MIT, Copyright (c) 2026 Sami Enazi),
 * engine/runtime/ppu/ppu_fs_mods.h and ppu_fs_mods_zip.h: the modular.json
 * reading and default picks, the "which folders does a mod apply" rule, the
 * zip-slip / program / size checks and the install through a hidden folder.
 * Reimplemented on std::filesystem and zlib, with a smaller JSON reader. */
#include "modfmt.h"
#include "modpatch.h"
#include "settings.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <zlib.h>
#ifndef _WIN32
#include <unistd.h>
#else
#include <process.h>
#define getpid _getpid
#endif

namespace fs = std::filesystem;

namespace modfmt {

static std::string lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
static bool ends_i(const std::string& s, const char* suf)
{
    const size_t n = strlen(suf);
    return s.size() >= n && lower(s.substr(s.size() - n)) == suf;
}
static bool ieq(const std::string& a, const std::string& b) { return lower(a) == lower(b); }
static const uint64_t kMaxJson = 1ull << 20;     /* a mod.json/modular.json over 1 MB is refused */
static const uint64_t kMaxFile = 512ull << 20;
static const uint64_t kMaxTotal = 2ull << 30;
static const uint32_t kMaxEntries = 20000;

static bool read_file(const std::string& p, std::string& out, uint64_t max)
{
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char b[8192];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) {
        out.append(b, n);
        if (out.size() > max) { fclose(f); return false; }
    }
    fclose(f);
    return true;
}

/* ---- JSON (mod.json, modular.json: comments and trailing commas allowed, as the Manager's reader takes them) ---- */
struct J {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;
    const J* get(const std::string& k) const { for (auto& p : o) if (ieq(p.first, k)) return &p.second; return nullptr; }
    std::string str(const std::string& k, const std::string& d = "") const { const J* j = get(k); return j && j->t == Str ? j->s : d; }
};
struct JP {
    const std::string& s; size_t i = 0; int depth = 0;
    explicit JP(const std::string& t) : s(t) {}
    void ws()
    {
        for (;;) {
            while (i < s.size() && isspace((unsigned char)s[i])) i++;
            if (s.compare(i, 2, "//") == 0) { while (i < s.size() && s[i] != '\n') i++; }
            else if (s.compare(i, 2, "/*") == 0) { const size_t e = s.find("*/", i + 2); i = e == std::string::npos ? s.size() : e + 2; }
            else break;
        }
    }
    bool str(std::string& out)
    {
        if (i >= s.size() || s[i] != '"') return false;
        i++; out.clear();
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < s.size()) {
                i++;
                switch (s[i]) {
                    case 'n': out += '\n'; break; case 't': out += '\t'; break; case 'r': out += '\r'; break;
                    case 'b': out += '\b'; break; case 'f': out += '\f'; break;
                    case 'u': {
                        if (i + 4 >= s.size()) return false;
                        unsigned v = (unsigned)strtoul(s.substr(i + 1, 4).c_str(), nullptr, 16);
                        i += 4;
                        if (v < 0x80) out += (char)v;
                        else if (v < 0x800) { out += (char)(0xC0 | (v >> 6)); out += (char)(0x80 | (v & 0x3F)); }
                        else { out += (char)(0xE0 | (v >> 12)); out += (char)(0x80 | ((v >> 6) & 0x3F)); out += (char)(0x80 | (v & 0x3F)); }
                        break;
                    }
                    default: out += s[i];
                }
                i++;
            } else out += s[i++];
        }
        if (i >= s.size()) return false;
        i++;
        return true;
    }
    bool val(J& j)
    {
        ws();
        if (i >= s.size() || ++depth > 32) return false;
        struct D { int& d; ~D() { d--; } } dd{ depth };
        const char c = s[i];
        if (c == '{') {
            j.t = J::Obj; i++;
            for (;;) {
                ws();
                if (i < s.size() && s[i] == '}') { i++; return true; }
                std::string k; J v;
                if (!str(k)) return false;
                ws();
                if (i >= s.size() || s[i] != ':') return false;
                i++;
                if (!val(v)) return false;
                j.o.emplace_back(k, std::move(v));
                ws();
                if (i < s.size() && s[i] == ',') i++;
                else if (i < s.size() && s[i] == '}') { i++; return true; }
                else return false;
            }
        }
        if (c == '[') {
            j.t = J::Arr; i++;
            for (;;) {
                ws();
                if (i < s.size() && s[i] == ']') { i++; return true; }
                J v;
                if (!val(v)) return false;
                j.a.push_back(std::move(v));
                ws();
                if (i < s.size() && s[i] == ',') i++;
                else if (i < s.size() && s[i] == ']') { i++; return true; }
                else return false;
            }
        }
        if (c == '"') { j.t = J::Str; return str(j.s); }
        const size_t b = i;
        while (i < s.size() && (isalnum((unsigned char)s[i]) || strchr("+-.", s[i]))) i++;
        if (i == b) return false;
        const std::string w = s.substr(b, i - b);
        if (w == "true" || w == "false") { j.t = J::Bool; j.s = w; }
        else if (w == "null") j.t = J::Null;
        else { j.t = J::Num; j.s = w; }
        return true;
    }
};
/* The file's top-level object; false if missing, too big or not one. */
static bool read_json(const std::string& path, J& out)
{
    std::string t;
    if (!read_file(path, t, kMaxJson)) return false;
    if (t.compare(0, 3, "\xEF\xBB\xBF") == 0) t.erase(0, 3);
    JP p(t);
    return p.val(out) && out.t == J::Obj;
}

/* ---- paths from untrusted places ---- */
static bool part_ok(const std::string& p, std::string* why)
{
    auto no = [&](const char* w) { if (why) *why = w; return false; };
    if (p.empty()) return no("an empty part in a path");
    if (p == "." || p == "..") return no("a . or .. in a path");
    for (char c : p) {
        const unsigned char u = (unsigned char)c;
        if (u < 0x20 || u > 0x7E) return no("a character outside plain ASCII");
        if (strchr("<>:\"|?*\\", c)) return no("a character a file name cannot have");
    }
    if (p.back() == '.' || p.back() == ' ') return no("a name that ends in a dot or a space");
    std::string b = lower(p.substr(0, p.find('.')));
    static const char* const dev[] = { "con", "prn", "aux", "nul", "clock$" };
    for (const char* d : dev) if (b == d) return no("a device name");
    if ((b.size() == 4 && (b.compare(0, 3, "com") == 0 || b.compare(0, 3, "lpt") == 0) && isdigit((unsigned char)b[3]))) return no("a device name");
    return true;
}
bool safe_rel(const std::string& in, std::string& out, std::string* why)
{
    std::string s = in;
    for (char& c : s) if (c == '\\') c = '/';
    if (s.empty()) { if (why) *why = "an empty name"; return false; }
    if (s[0] == '/') { if (why) *why = "an absolute path"; return false; }
    if (s.size() >= 2 && s[1] == ':') { if (why) *why = "a drive letter"; return false; }
    out.clear();
    size_t p = 0;
    for (;;) {
        const size_t q = s.find('/', p);
        const std::string part = s.substr(p, q == std::string::npos ? std::string::npos : q - p);
        if (!part_ok(part, why)) return false;
        out += (out.empty() ? "" : "/") + part;
        if (q == std::string::npos) break;
        p = q + 1;
    }
    return true;
}
bool safe_name(const std::string& n) { return n.find('/') == std::string::npos && n.find('\\') == std::string::npos && part_ok(n, nullptr) && n[0] != '.'; }

static std::string norm_rel(const std::string& in)
{
    std::string s = in, o;
    for (char& c : s) if (c == '\\') c = '/';
    size_t p = 0;
    while (p <= s.size()) {
        const size_t q = s.find('/', p);
        const std::string part = s.substr(p, q == std::string::npos ? std::string::npos : q - p);
        if (!part.empty() && part != ".") o += (o.empty() ? "" : "/") + part;
        if (q == std::string::npos) break;
        p = q + 1;
    }
    return o;
}

std::string section_of(const std::string& dir) { return "mod.pack." + dir; }

/* ---- reading a mod ---- */
static std::string clean_id(std::string s)
{
    /* ids are saved as "pick = a,b" in settings.ini: no separators or line breaks in them */
    for (char& c : s) if ((unsigned char)c < 32 || c == ',' || c == '[' || c == ']' || c == '=' || c == '#' || c == ';') c = '_';
    return s;
}
static void read_modular(const std::string& path, Info& m)
{
    J j;
    if (!read_json(path, j)) return;
    std::set<std::string> used;
    auto parse = [&](const J& node, const std::string& fallback, Group& g) {
        std::string id = clean_id(node.str("id", node.str("name", fallback)));
        if (id.empty()) id = fallback;
        std::string uid = id;
        for (int k = 2; !used.insert(lower(uid)).second; k++) uid = id + "_" + std::to_string(k);
        Opt o;
        o.id = uid; o.name = node.str("name", uid);
        if (o.name.empty()) o.name = uid;
        std::set<std::string> seen;
        if (const J* ps = node.get("paths")) if (ps->t == J::Arr)
            for (const J& x : ps->a) {
                if (x.t != J::Str) continue;
                const std::string r = norm_rel(x.s);
                if (!r.empty() && seen.insert(lower(r)).second) o.paths.push_back(r);
            }
        g.opts.push_back(o);
    };
    if (const J* ms = j.get("modules")) if (ms->t == J::Arr) {
        Group g; int k = 0;
        for (const J& x : ms->a) { k++; if (x.t == J::Obj) parse(x, "module_" + std::to_string(k), g); }
        if (!g.opts.empty()) m.groups.push_back(g);
    }
    if (const J* gs = j.get("groups")) if (gs->t == J::Arr) {
        int k = 0;
        for (const J& gr : gs->a) {
            k++;
            if (gr.t != J::Obj) continue;
            Group g;
            g.id = clean_id(gr.str("id", "group_" + std::to_string(k)));
            if (g.id.empty()) g.id = "group_" + std::to_string(k);
            g.name = gr.str("name", g.id);
            g.dropdown = ieq(gr.str("type", "toggle"), "dropdown");
            const J* os = gr.get("options");
            if (!os || os->t != J::Arr) continue;
            int n = 0;
            for (const J& o : os->a) { n++; if (o.t == J::Obj) parse(o, g.id + "_option_" + std::to_string(n), g); }
            if (!g.opts.empty()) m.groups.push_back(g);
        }
    }
}

static std::string game_key(const std::string& v)
{
    const std::string s = lower(v);
    if (s == "inf2" || s == "infamous2" || s == "i2") return "inf2";
    if (s == "inf1" || s == "infamous1" || s == "infamous") return "inf1";
    if (s == "fob" || s == "festivalofblood" || s == "festival_of_blood") return "fob";
    return s;
}

bool read_info(const std::string& mods_dir, const std::string& dir, Info& m)
{
    m = Info();
    m.dir = dir; m.name = dir;
    const std::string base = mods_dir + "/" + dir;
    J j;
    if (!read_json(base + "/mod.json", j)) return false;
    m.manager = true;
    m.name = j.str("name", dir); if (m.name.empty()) m.name = dir;
    m.author = j.str("author"); m.version = j.str("version"); m.description = j.str("description");
    m.game = game_key(j.str("game"));
    if (m.game != "inf2")
        m.err = m.game.empty() ? "its mod.json does not name the game" :
                m.game == "inf1" ? "made for inFAMOUS, not inFAMOUS 2" :
                m.game == "fob" ? "made for Festival of Blood, not inFAMOUS 2" : "made for another game";
    read_modular(base + "/modular.json", m);
    return true;
}

std::set<std::string> picks(const Info& m, const std::string& saved_text, bool have)
{
    std::set<std::string> saved, out;
    for (size_t p = 0; p < saved_text.size();) {
        size_t q = saved_text.find(',', p);
        if (q == std::string::npos) q = saved_text.size();
        std::string t = saved_text.substr(p, q - p);
        while (!t.empty() && t.front() == ' ') t.erase(0, 1);
        while (!t.empty() && t.back() == ' ') t.pop_back();
        if (!t.empty()) saved.insert(lower(t));
        p = q + 1;
    }
    for (const Group& g : m.groups) {
        if (!g.dropdown) {
            for (const Opt& o : g.opts) if (!have || saved.empty() || saved.count(lower(o.id))) out.insert(o.id);
            continue;
        }
        const Opt* chosen = nullptr;
        for (const Opt& o : g.opts) if (saved.count(lower(o.id))) { chosen = &o; break; }
        out.insert((chosen ? chosen : &g.opts[0])->id);
    }
    return out;
}
std::string picks_text(const std::set<std::string>& p)
{
    std::string t;
    for (const std::string& s : p) t += (t.empty() ? "" : ",") + s;
    return t;
}

static bool is_link(const fs::path& p) { std::error_code ec; return fs::is_symlink(p, ec); }
static bool is_dir_nolink(const fs::path& p) { std::error_code ec; return fs::is_directory(p, ec) && !is_link(p); }

std::vector<std::string> roots(const std::string& mods_dir, const Info& m, const std::set<std::string>& picked)
{
    std::vector<std::string> out;
    const std::string base = mods_dir + "/" + m.dir;
    if (is_link(base)) return out;
    if (m.groups.empty()) {
        const std::string files = base + "/files";
        out.push_back(is_dir_nolink(files) ? files : base);
        return out;
    }
    std::vector<std::string> rel;
    for (const Group& g : m.groups)
        for (const Opt& o : g.opts) {
            if (!picked.count(o.id)) continue;
            for (const std::string& p : o.paths) {
                if (p.find("..") != std::string::npos || p[0] == '.') continue;   /* inside the mod, no dot folders */
                if (std::find_if(rel.begin(), rel.end(), [&](const std::string& r) { return ieq(r, p); }) == rel.end()) rel.push_back(p);
            }
        }
    std::stable_sort(rel.begin(), rel.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    for (const std::string& p : rel)
        if (is_dir_nolink(base + "/" + p)) out.push_back(base + "/" + p);
    return out;
}

Counts count(const std::string& root)
{
    Counts c;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        if (it.depth() > 8) { it.disable_recursion_pending(); continue; }
        if (it->is_symlink(ec) || !it->is_regular_file(ec)) continue;
        const std::string rel = fs::relative(it->path(), root, ec).generic_string();
        const std::string l = lower(rel);
        const std::string n = it->path().filename().string();
        if (l.find("texture_patches/") == 0 || l.find("/texture_patches/") != std::string::npos) { if (ends_i(n, ".dds")) c.tex++; }
        else if (l.find("xpps_patches/") == 0 || l.find("/xpps_patches/") != std::string::npos) { if (ends_i(n, ".bin")) c.xpps++; }
        else if (ends_i(n, ".xpps") || ends_i(n, ".xpp")) c.whole++;
    }
    return c;
}

/* ---- the env the file layer reads ---- */
static const char* mods_dir_of() { return port_mods_dir(); }

std::string roots_env(const port_settings* s)
{
    std::string env;
    const std::string list = s->mods_on;
    for (size_t p = 0; p < list.size();) {
        size_t q = list.find(',', p);
        if (q == std::string::npos) q = list.size();
        std::string d = list.substr(p, q - p);
        p = q + 1;
        while (!d.empty() && d.front() == ' ') d.erase(0, 1);
        while (!d.empty() && d.back() == ' ') d.pop_back();
        if (d.empty() || d[0] == '.' || d.find('/') != std::string::npos || d.find('\\') != std::string::npos) continue;
        Info m;
        if (!read_info(mods_dir_of(), d, m) || !m.err.empty()) continue;
        const char* saved = port_mod_opt(section_of(d).c_str(), "pick");
        for (const std::string& r : roots(mods_dir_of(), m, picks(m, saved ? saved : "", saved != nullptr)))
            if (r.find('|') == std::string::npos) env += (env.empty() ? "" : "|") + r;
    }
    return env;
}

/* ---- names the game's loaders take ---- */
/* toolkit libs/video/rsx_remaster_texpack.c, tp_parse_key + tp_is_dds: 16 hex digits, then the end, '_', '.' or '-';
 * the extension is exactly .png, .PNG, .dds or .DDS. */
bool tex_pack_key(const std::string& name, uint64_t* key)
{
    if (name.size() < 20) return false;
    for (int i = 0; i < 16; i++) if (!isxdigit((unsigned char)name[(size_t)i])) return false;
    const char c = name[16];
    if (c != '_' && c != '.' && c != '-') return false;
    const std::string e = name.substr(name.size() - 4);
    if (e != ".png" && e != ".PNG" && e != ".dds" && e != ".DDS") return false;
    if (key) *key = strtoull(name.substr(0, 16).c_str(), nullptr, 16);
    return true;
}
/* libs/video/rsx_remaster_shader.c, parse_name: vs_ / ps_, 16 hex digits, then exactly .hlsl or .patch (lower case). */
bool shader_file_name(const std::string& n, uint64_t* hash, bool* ps, bool* patch)
{
    if (n.size() < 3 + 16 + 5 || !((n[0] == 'v' || n[0] == 'p') && n[1] == 's' && n[2] == '_')) return false;
    for (int i = 0; i < 16; i++) if (!isxdigit((unsigned char)n[3 + (size_t)i])) return false;
    const std::string e = n.substr(19);
    if (e != ".hlsl" && e != ".patch") return false;
    if (hash) *hash = strtoull(n.substr(3, 16).c_str(), nullptr, 16);
    if (ps) *ps = n[0] == 'p';
    if (patch) *patch = e == ".patch";
    return true;
}

/* toolkit runtime/ppu/ppu_fs_modfmt.h, parse_tex_name / parse_xp_name (the Mod Manager's names), same rules. */
static int imax(int a, int b) { return a > b ? a : b; }
static bool is_hex8(const std::string& s, size_t at)
{
    if (at + 8 > s.size()) return false;
    for (size_t i = at; i < at + 8; i++) if (!isxdigit((unsigned char)s[i])) return false;
    return true;
}
/* (?:^|_)(?:data)?([0-9a-f]{8})_.*?(\d+)x(\d+)_(DXT[135])_m(\d+)\.dds$ */
bool parse_tex_patch_name(const std::string& nm, uint32_t& off, int& w, int& h, std::string& fmt, int& mips)
{
    const std::string s = lower(nm);
    if (!ends_i(s, ".dds")) return false;
    size_t q = s.size() - 4, m_end = q;
    while (q > 0 && isdigit((unsigned char)s[q - 1])) q--;
    if (q == m_end || q < 2 || s.compare(q - 2, 2, "_m")) return false;
    mips = atoi(s.substr(q, m_end - q).c_str());
    q -= 2;
    if (q < 5 || s.compare(q - 4, 3, "dxt") || (s[q - 1] != '1' && s[q - 1] != '3' && s[q - 1] != '5') || s[q - 5] != '_') return false;
    fmt = std::string("DXT") + s[q - 1];
    q -= 5;
    const size_t h_end = q;
    while (q > 0 && isdigit((unsigned char)s[q - 1])) q--;
    if (q == h_end || q < 1 || s[q - 1] != 'x') return false;
    h = atoi(s.substr(q, h_end - q).c_str());
    const size_t x_at = q - 1;
    size_t wq = x_at;
    while (wq > 0 && isdigit((unsigned char)s[wq - 1])) wq--;
    if (wq == x_at) return false;
    for (size_t i = 0; i < s.size(); i++) {
        if (i && s[i - 1] != '_') continue;
        size_t hx = std::string::npos;
        if (!s.compare(i, 4, "data") && is_hex8(s, i + 4) && i + 12 < s.size() && s[i + 12] == '_') hx = i + 4;
        else if (is_hex8(s, i) && i + 8 < s.size() && s[i + 8] == '_') hx = i;
        if (hx == std::string::npos) continue;
        const size_t region = hx + 9;
        if (region >= x_at) continue;
        const size_t ws = (size_t)imax((int)region, (int)wq);
        w = atoi(s.substr(ws, x_at - ws).c_str());
        off = (uint32_t)strtoul(s.substr(hx, 8).c_str(), nullptr, 16);
        return true;
    }
    return false;
}
/* ^file_(\d+)_([0-9a-f]{8})(?:_offset_([0-9a-f]{8}))?\.bin$ */
bool parse_xpps_patch_name(const std::string& nm, int& index, uint32_t& abs, bool& chunk, uint32_t& choff)
{
    const std::string s = lower(nm);
    if (s.compare(0, 5, "file_") || !ends_i(s, ".bin")) return false;
    size_t q = 5;
    const size_t d0 = q;
    while (q < s.size() && isdigit((unsigned char)s[q])) q++;
    if (q == d0 || q >= s.size() || s[q] != '_' || !is_hex8(s, q + 1)) return false;
    index = atoi(s.substr(d0, q - d0).c_str());
    abs = (uint32_t)strtoul(s.substr(q + 1, 8).c_str(), nullptr, 16);
    q += 9;
    chunk = false; choff = 0;
    if (q == s.size() - 4) return true;
    if (s.compare(q, 8, "_offset_") || !is_hex8(s, q + 8) || q + 16 != s.size() - 4) return false;
    chunk = true;
    choff = (uint32_t)strtoul(s.substr(q + 8, 8).c_str(), nullptr, 16);
    return true;
}

/* ---- the enabled mods, with their kit folders ---- */
static std::vector<std::string> enabled_dirs(const port_settings* s)
{
    std::vector<std::string> v;
    const std::string list = s->mods_on;
    for (size_t p = 0; p < list.size();) {
        size_t q = list.find(',', p);
        if (q == std::string::npos) q = list.size();
        std::string d = list.substr(p, q - p);
        p = q + 1;
        while (!d.empty() && d.front() == ' ') d.erase(0, 1);
        while (!d.empty() && d.back() == ' ') d.pop_back();
        if (d.empty() || d[0] == '.' || d.find('/') != std::string::npos || d.find('\\') != std::string::npos) continue;
        if (std::find(v.begin(), v.end(), d) == v.end()) v.push_back(d);
    }
    return v;
}
static std::string plain_name(const std::string& dir)
{
    std::string t;
    if (read_file(std::string(mods_dir_of()) + "/" + dir + "/mod.ini", t, kMaxJson)) {
        size_t p = 0;
        while (p < t.size()) {
            size_t e = t.find('\n', p);
            if (e == std::string::npos) e = t.size();
            std::string l = t.substr(p, e - p);
            p = e + 1;
            const size_t eq = l.find('=');
            if (eq == std::string::npos) continue;
            std::string k = l.substr(0, eq), v = l.substr(eq + 1);
            auto tr = [](std::string& x) {
                while (!x.empty() && isspace((unsigned char)x.back())) x.pop_back();
                while (!x.empty() && isspace((unsigned char)x.front())) x.erase(0, 1);
            };
            tr(k); tr(v);
            if (k == "name" && !v.empty()) return v;
        }
    }
    return dir;
}

/* Folders of the kit inside a mod: its own, then the chosen options'. */
static void kit_dirs(const std::string& base, const Info& m, const std::vector<std::string>& opt_roots, const char* sub, std::vector<std::string>& out)
{
    const std::string b = base + "/" + sub;
    if (is_dir_nolink(b)) out.push_back(b);
    if (!m.groups.empty())
        for (const std::string& r : opt_roots) {
            const std::string o = r + "/" + sub;
            if (is_dir_nolink(o) && std::find(out.begin(), out.end(), o) == out.end()) out.push_back(o);
        }
}

std::vector<Use> enabled_uses(const port_settings* s)
{
    std::vector<Use> out;
    for (const std::string& d : enabled_dirs(s)) {
        const std::string base = std::string(mods_dir_of()) + "/" + d;
        if (!is_dir_nolink(base)) continue;
        Use u;
        u.dir = d; u.name = d;
        Info m;
        const bool mf = read_info(mods_dir_of(), d, m);
        std::vector<std::string> opt_roots;
        if (mf) {
            if (!m.err.empty()) continue;
            u.manager = true;
            u.name = m.name;
            const char* saved = port_mod_opt(section_of(d).c_str(), "pick");
            u.roots = roots(mods_dir_of(), m, picks(m, saved ? saved : "", saved != nullptr));
            opt_roots = u.roots;
        } else u.name = plain_name(d);
        if (!mf || m.groups.empty()) {
            const std::string files = base + "/files";
            if (is_dir_nolink(files)) u.files_dir = files;
        }
        kit_dirs(base, m, opt_roots, "textures", u.tex_dirs);
        kit_dirs(base, m, opt_roots, "shaders", u.shader_dirs);
        out.push_back(std::move(u));
    }
    return out;
}

static int count_dir(const std::string& dir, bool tex)
{
    int n = 0;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_symlink(ec) || !it->is_regular_file(ec)) continue;
        const std::string nm = it->path().filename().string();
        if (tex ? tex_pack_key(nm, nullptr) : shader_file_name(nm, nullptr, nullptr, nullptr)) n++;
    }
    return n;
}

SdkCounts sdk_counts(const std::string& mods_dir, const Info& m, bool manager)
{
    SdkCounts c;
    const std::string base = mods_dir + "/" + m.dir;
    if (is_link(base)) return c;
    std::set<std::string> all;
    for (const Group& g : m.groups) for (const Opt& o : g.opts) all.insert(o.id);
    std::vector<std::string> opt_roots = manager ? roots(mods_dir, m, all) : std::vector<std::string>();
    std::vector<std::string> td, sd;
    kit_dirs(base, m, opt_roots, "textures", td);
    kit_dirs(base, m, opt_roots, "shaders", sd);
    for (const std::string& d : td) c.textures += count_dir(d, true);
    for (const std::string& d : sd) c.shaders += count_dir(d, false);
    for (const modpatch::Patch& p : modpatch::load_mod(mods_dir, m.dir, nullptr)) { if (p.err.empty() && modpatch::check(p, modpatch::default_layout()).empty()) c.patches++; else c.patches_bad++; }
    if (!manager || m.groups.empty()) {
        const std::string files = base + "/files";
        std::error_code ec;
        if (is_dir_nolink(files))
            for (fs::recursive_directory_iterator it(files, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
                if (it.depth() > 8) { it.disable_recursion_pending(); continue; }
                if (it->is_symlink(ec) || !it->is_regular_file(ec)) continue;
                const std::string rel = lower(fs::relative(it->path(), files, ec).generic_string()), n = it->path().filename().string();
                if (rel.find("texture_patches/") == 0 || rel.find("xpps_patches/") == 0 || rel.find("/texture_patches/") != std::string::npos ||
                    rel.find("/xpps_patches/") != std::string::npos || ends_i(n, ".xpps") || ends_i(n, ".xpp"))
                    continue;
                c.loose++;
            }
    }
    return c;
}

/* ---- clashes ---- */
namespace {
struct Rng { int mod; std::string tag; uint64_t lo, hi; uint64_t order[3]; std::string order_name; };

void add_mod(std::vector<int>& v, int m) { if (std::find(v.begin(), v.end(), m) == v.end()) v.push_back(m); }
}  // namespace

std::vector<Conflict> conflicts(const port_settings* s)
{
    std::vector<Conflict> out;
    const std::vector<Use> uses = enabled_uses(s);
    std::map<std::string, std::vector<int>> keyed;   /* "kind\n what" -> mods in load order */
    std::map<std::string, std::vector<Rng>> ranged;  /* "kind\n what" (target + packed file) -> byte ranges */
    auto claim = [&](const char* kind, const std::string& what, int mod) { add_mod(keyed[std::string(kind) + "\n" + what], mod); };
    char b[64];
    for (size_t i = 0; i < uses.size(); i++) {
        const Use& u = uses[i];
        const int mi = (int)i;
        for (const std::string& r : u.roots) {   /* Manager folders */
            std::error_code ec;
            for (fs::recursive_directory_iterator it(r, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
                if (it.depth() > 8) { it.disable_recursion_pending(); continue; }
                if (it->is_symlink(ec)) { it.disable_recursion_pending(); continue; }
                if (!it->is_regular_file(ec)) continue;
                std::vector<std::string> parts;
                for (const fs::path& p : fs::relative(it->path(), r, ec)) parts.push_back(p.string());
                const std::string name = parts.back();
                size_t pf = parts.size();
                bool is_tex = false;
                for (size_t k = 0; k + 2 < parts.size(); k++) {
                    const std::string c = lower(parts[k]);
                    if (c == "texture_patches" || c == "xpps_patches") { pf = k; is_tex = c == "texture_patches"; break; }
                }
                if (pf < parts.size()) {
                    if (pf + 3 != parts.size()) continue;
                    const std::string target = lower(parts[pf + 1]);
                    if (is_tex) {
                        uint32_t off; int w, h, mips; std::string fmt;
                        if (!parse_tex_patch_name(name, off, w, h, fmt, mips) || w <= 0 || h <= 0 || mips <= 0 || mips > 16) continue;
                        snprintf(b, sizeof b, "@0x%08X", off);
                        claim("texture patch", target + b, mi);
                    } else {
                        int idx; uint32_t abs, choff; bool chunk;
                        if (!parse_xpps_patch_name(name, idx, abs, chunk, choff)) continue;
                        std::error_code e2;
                        const uint64_t sz = fs::file_size(it->path(), e2);
                        Rng g;
                        g.mod = mi; g.lo = chunk ? choff : 0; g.hi = chunk ? (uint64_t)choff + sz : (1ull << 40);
                        g.order[0] = (uint64_t)idx; g.order[1] = abs; g.order_name = lower(name);
                        g.tag = chunk ? "bytes " + std::to_string(choff) + "+" + std::to_string(sz) : "whole file";
                        ranged[std::string("xpps patch\n") + target + " packed file " + std::to_string(idx)].push_back(g);
                    }
                } else if (ends_i(name, ".xpps") || ends_i(name, ".xpp")) claim("file", lower(name), mi);
            }
        }
        if (!u.files_dir.empty()) {   /* loose files mirroring USRDIR */
            std::error_code ec;
            for (fs::recursive_directory_iterator it(u.files_dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
                if (it.depth() > 8) { it.disable_recursion_pending(); continue; }
                if (it->is_symlink(ec) || !it->is_regular_file(ec)) continue;
                const std::string n = it->path().filename().string();
                if (ends_i(n, ".xpps") || ends_i(n, ".xpp")) continue;   /* the Manager layer's, above */
                claim("file", lower(fs::relative(it->path(), u.files_dir, ec).generic_string()), mi);
            }
        }
        for (const std::string& d : u.tex_dirs) {
            std::error_code ec;
            for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) {
                uint64_t key;
                if (it->is_symlink(ec) || !it->is_regular_file(ec) || !tex_pack_key(it->path().filename().string(), &key)) continue;
                snprintf(b, sizeof b, "%016llx", (unsigned long long)key);
                claim("texture", b, mi);
            }
        }
        for (const std::string& d : u.shader_dirs) {
            std::error_code ec;
            for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) {
                uint64_t h; bool ps, patch;
                if (it->is_symlink(ec) || !it->is_regular_file(ec) || !shader_file_name(it->path().filename().string(), &h, &ps, &patch)) continue;
                snprintf(b, sizeof b, "%s_%016llx", ps ? "ps" : "vs", (unsigned long long)h);
                claim("shader", b, mi);
            }
        }
    }
    for (auto& kv : keyed) {
        if (kv.second.size() < 2) continue;
        const size_t nl = kv.first.find('\n');
        Conflict c;
        c.kind = kv.first.substr(0, nl); c.what = kv.first.substr(nl + 1);
        for (int mi : kv.second) c.mods.push_back(uses[(size_t)mi].name);
        c.winner = c.mods.back();
        out.push_back(c);
    }
    /* packed-file patches: the game applies them by (file index, offset, name), so the later one in that order wins the overlap */
    for (auto& kv : ranged) {
        std::vector<Rng>& v = kv.second;
        std::stable_sort(v.begin(), v.end(), [](const Rng& a, const Rng& c) {
            if (a.order[0] != c.order[0]) return a.order[0] < c.order[0];
            if (a.order[1] != c.order[1]) return a.order[1] < c.order[1];
            return a.order_name < c.order_name; });
        std::set<std::pair<int, int>> done;
        for (size_t i = 0; i < v.size(); i++)
            for (size_t j = i + 1; j < v.size(); j++) {
                if (v[i].mod == v[j].mod || !(v[i].lo < v[j].hi && v[j].lo < v[i].hi)) continue;
                if (!done.insert({ (int)i, (int)j }).second) continue;
                const size_t nl = kv.first.find('\n');
                Conflict c;
                c.kind = kv.first.substr(0, nl);
                c.what = kv.first.substr(nl + 1) + " (" + v[i].tag + " and " + v[j].tag + ")";
                c.mods = { uses[(size_t)v[i].mod].name, uses[(size_t)v[j].mod].name };
                c.winner = c.mods.back();
                out.push_back(c);
                if (out.size() > 400) return out;
            }
    }
    /* data patches: overlapping bytes between mods */
    struct Pr { uint64_t lo, hi; int mod; std::string id; };
    std::vector<Pr> pr;
    {
        std::map<std::string, int> idx;
        for (size_t i = 0; i < uses.size(); i++) idx[uses[i].dir] = (int)i;
        for (const modpatch::Enabled& e : modpatch::enabled_patches(s)) {
            auto it = idx.find(e.mod_dir);
            if (it == idx.end()) continue;
            for (const modpatch::Write& w : e.patch.writes) pr.push_back({ w.addr, (uint64_t)w.addr + w.bytes.size(), it->second, e.patch.id });
        }
    }
    std::stable_sort(pr.begin(), pr.end(), [](const Pr& a, const Pr& c) { return a.lo < c.lo; });
    std::set<std::pair<std::string, std::string>> seen;
    for (size_t i = 0; i < pr.size() && out.size() <= 400; i++)
        for (size_t j = i + 1; j < pr.size() && pr[j].lo < pr[i].hi; j++) {
            if (pr[i].mod == pr[j].mod) continue;
            const Pr& a = pr[i].mod < pr[j].mod ? pr[i] : pr[j];
            const Pr& c = pr[i].mod < pr[j].mod ? pr[j] : pr[i];
            const std::string k1 = uses[(size_t)a.mod].dir + "/" + a.id, k2 = uses[(size_t)c.mod].dir + "/" + c.id;
            if (!seen.insert({ k1, k2 }).second) continue;
            snprintf(b, sizeof b, "0x%08llX", (unsigned long long)(pr[j].lo));
            Conflict cf;
            cf.kind = "patch"; cf.what = std::string("bytes at ") + b + " (" + a.id + " and " + c.id + ")";
            cf.mods = { uses[(size_t)a.mod].name, uses[(size_t)c.mod].name };
            cf.winner = cf.mods.back();
            out.push_back(cf);
        }
    return out;
}

std::string conflict_line(const Conflict& c)
{
    std::string m;
    for (const std::string& x : c.mods) m += (m.empty() ? "" : ", ") + x;
    return c.kind + " " + c.what + ": " + m + " -> " + c.winner + " wins";
}

/* ---- the env the loaders read ---- */
static void put_env(const char* name, const std::string& v)
{
    if (!getenv(name)) { port_settings_put(name, v.c_str()); return; }   /* registers it for a restart's environment */
#ifdef _WIN32
    _putenv_s(name, v.c_str());
#else
    setenv(name, v.c_str(), 1);
#endif
}
static std::vector<std::string> split_bar(const char* e)
{
    std::vector<std::string> v;
    for (const char* p = e; p && *p;) {
        const char* q = strchr(p, '|');
        const size_t n = q ? (size_t)(q - p) : strlen(p);
        if (n) v.emplace_back(p, n);
        p = q ? q + 1 : p + n;
    }
    return v;
}
static std::string join_bar(const std::vector<std::string>& v)
{
    std::string o;
    for (const std::string& s : v) o += (o.empty() ? "" : "|") + s;
    return o;
}

/* The folders for the texture loader: whatever PS3RECOMP_TEXPACK_DIR already
 * names (user/texpack) first, then the mods' in reverse load order (the last
 * enabled mod wins). `shaders`: the same for PS3RECOMP_SHADER_MODS, but the
 * mods go before the remaster's own folder, which they may override. */
std::string kit_env_value(const std::vector<std::string>& existing, const std::vector<Use>& uses, bool shaders)
{
    std::vector<std::string> mine;
    for (size_t i = uses.size(); i-- > 0;) {
        const std::vector<std::string>& d = shaders ? uses[i].shader_dirs : uses[i].tex_dirs;
        for (size_t k = d.size(); k-- > 0;)
            if (d[k].find('|') == std::string::npos) mine.push_back(d[k]);
    }
    std::vector<std::string> v = existing;
    size_t at = v.size();
    if (shaders && !v.empty()) {
        const std::string& last = v.back();
        const std::string tail = "remaster/shaders";
        if (last.size() >= tail.size() && last.compare(last.size() - tail.size(), tail.size(), tail) == 0) at = v.size() - 1;
    }
    for (const std::string& m : mine)
        if (std::find(v.begin(), v.end(), m) == v.end()) { v.insert(v.begin() + (long)at, m); at++; }
    return join_bar(v);
}

void export_env(const port_settings* s)
{
    static std::string keep, cache;
    const std::vector<Use> uses = enabled_uses(s);
    keep = roots_env(s);
    if (!keep.empty()) {
        const char* ud = getenv("PS3_USER_DIR");
        cache = std::string(ud && *ud ? ud : "user") + "/modcache";
        port_settings_put("PS3_MODFMT_ROOTS", keep.c_str());
        port_settings_put("PS3_MODFMT_CACHE", cache.c_str());
    }
    /* loose files mirroring USRDIR, in load order. settings.cpp hands over the plain mods (no mod.json);
     * a mod.json mod with files/ and no options joins them here, so the whole list stays in load order. */
    {
        std::string plain, all;
        for (const Use& u : uses) {
            if (u.files_dir.empty()) continue;
            const std::string root = std::string(mods_dir_of()) + "/" + u.dir;
            all += (all.empty() ? "" : "|") + root;
            if (!u.manager) plain += (plain.empty() ? "" : "|") + root;
        }
        const char* cur = getenv("PS3_MODS");
        if (all != plain && (!cur || plain == cur)) put_env("PS3_MODS", all);
    }
    /* textures and shaders of the mods, behind the player's own folders */
    bool any_tex = false, any_sh = false;
    for (const Use& u : uses) { any_tex |= !u.tex_dirs.empty(); any_sh |= !u.shader_dirs.empty(); }
    if (any_tex) put_env("PS3RECOMP_TEXPACK_DIR", kit_env_value(split_bar(getenv("PS3RECOMP_TEXPACK_DIR")), uses, false));
    if (any_sh) put_env("PS3RECOMP_SHADER_MODS", kit_env_value(split_bar(getenv("PS3RECOMP_SHADER_MODS")), uses, true));
    for (const Use& u : uses) {
        const SdkCounts c = [&] { Info m; read_info(mods_dir_of(), u.dir, m); m.dir = u.dir; return sdk_counts(mods_dir_of(), m, u.manager); }();
        if (c.textures || c.shaders || c.patches || c.patches_bad || c.loose)
            fprintf(stderr, "[mods] %s: %d texture(s), %d shader file(s), %d data patch(es)%s, %d loose file(s)\n", u.dir.c_str(), c.textures,
                    c.shaders, c.patches, c.patches_bad ? (" (+" + std::to_string(c.patches_bad) + " refused)").c_str() : "", c.loose);
    }
    for (const Conflict& c : conflicts(s)) fprintf(stderr, "[mods] clash: %s\n", conflict_line(c).c_str());
    modpatch::configure(s);
}

/* ---- zips ---- */
/* ADAPTED from SamiEnazi/infamous2-port ppu_fs_mods_zip.h: kModExt / kProgram. */
static const char* const kModExt[] = { "json", "xpps", "xpp", "dds", "bin", "png", "jpg", "jpeg", "txt", "md",
                                       "ini", "hlsl", "patch", "bik" };   /* the kit: data patches, shaders, loose videos */
static const char* const kProgram[] = {
    "exe", "dll", "bat", "cmd", "ps1", "psm1", "psd1", "ps1xml", "vbs", "vbe", "vb", "js", "jse", "wsf", "wsh", "ws",
    "msi", "msp", "mst", "scr", "com", "pif", "cpl", "hta", "lnk", "url", "scf", "inf", "reg", "chm", "msc",
    "py", "pyw", "pyc", "pyo", "pyd", "pyz", "jar", "class", "sys", "drv", "ocx", "efi", "xll", "gadget",
    "application", "appx", "appxbundle", "msix", "msixbundle", "sh", "so", "dylib", "elf", "apk", "app",
    "bash", "zsh", "fish", "pl", "rb", "php", "desktop", "run", "AppImage",
};
static std::string ext_of(const std::string& rel)
{
    const size_t s = rel.find_last_of('/');
    const std::string b = s == std::string::npos ? rel : rel.substr(s + 1);
    const size_t d = b.find_last_of('.');
    return d == std::string::npos || d == 0 ? std::string() : lower(b.substr(d + 1));
}
static bool in_list(const std::string& e, const char* const* v, size_t n)
{
    for (size_t i = 0; i < n; i++) if (e == lower(v[i])) return true;
    return false;
}
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

struct Ent { std::string name; uint32_t crc = 0, csize = 0, usize = 0, lho = 0; uint16_t method = 0, flags = 0; bool dir = false; };
struct Zip {
    FILE* f = nullptr;
    uint64_t size = 0, cd_off = 0;
    std::vector<Ent> ents;
    ~Zip() { if (f) fclose(f); }
    bool read_at(uint64_t at, void* out, size_t n)
    {
#ifdef _WIN32
        if (_fseeki64(f, (__int64)at, SEEK_SET) != 0) return false;
#else
        if (fseeko(f, (off_t)at, SEEK_SET) != 0) return false;
#endif
        return fread(out, 1, n, f) == n;
    }
};

/* The central directory (stored and deflated entries; ZIP64, split and
 * encrypted archives are refused). Adapted from SamiEnazi's zip_open. */
static bool zip_open(const std::string& path, Zip& z, std::string& err)
{
    z.f = fopen(path.c_str(), "rb");
    if (!z.f) { err = "it cannot be opened"; return false; }
    fseeko(z.f, 0, SEEK_END);
    const int64_t n = (int64_t)ftello(z.f);
    z.size = n > 0 ? (uint64_t)n : 0;
    if (z.size < 22) { err = "it is not a zip file"; return false; }
    if (z.size >= (4ull << 30)) { err = "it is 4 GB or bigger (ZIP64), which this reader does not take"; return false; }
    const size_t tail = (size_t)(z.size < 65557 ? z.size : 65557);
    std::vector<uint8_t> t(tail);
    if (!z.read_at(z.size - tail, t.data(), tail)) { err = "it cannot be read"; return false; }
    size_t e = (size_t)-1;
    for (size_t i = tail - 22 + 1; i-- > 0;)
        if (le32(&t[i]) == 0x06054b50u && i + 22 + le16(&t[i + 20]) <= tail) { e = i; break; }
    if (e == (size_t)-1) { err = "it is not a zip file (no central directory)"; return false; }
    if (e >= 20 && le32(&t[e - 20]) == 0x07064b50u) { err = "it is a ZIP64 archive, which this reader does not take"; return false; }
    const uint8_t* r = &t[e];
    const uint64_t eocd = z.size - tail + e;
    const uint16_t disk = le16(r + 4), cd_disk = le16(r + 6), n_disk = le16(r + 8), cnt = le16(r + 10);
    const uint32_t cd_size = le32(r + 12), cd_off = le32(r + 16);
    if (cnt == 0xFFFF || n_disk == 0xFFFF || cd_size == 0xFFFFFFFFu || cd_off == 0xFFFFFFFFu) { err = "it is a ZIP64 archive, which this reader does not take"; return false; }
    if (disk || cd_disk || n_disk != cnt) { err = "it is split into several parts"; return false; }
    if (cnt > kMaxEntries) { err = "it has more than 20,000 entries"; return false; }
    if ((uint64_t)cd_off + cd_size > eocd) { err = "it is damaged (its central directory is out of place)"; return false; }
    std::vector<uint8_t> cd(cd_size);
    if (cd_size && !z.read_at(cd_off, cd.data(), cd_size)) { err = "it cannot be read"; return false; }
    size_t p = 0;
    for (uint32_t k = 0; k < cnt; k++) {
        if (p + 46 > cd.size() || le32(&cd[p]) != 0x02014b50u) { err = "it is damaged (its central directory is broken)"; return false; }
        const uint8_t* c = &cd[p];
        Ent x;
        x.flags = le16(c + 8); x.method = le16(c + 10); x.crc = le32(c + 16);
        x.csize = le32(c + 20); x.usize = le32(c + 24); x.lho = le32(c + 42);
        const size_t nl = le16(c + 28), xl = le16(c + 30), cl = le16(c + 32);
        if (p + 46 + nl + xl + cl > cd.size()) { err = "it is damaged (its central directory is broken)"; return false; }
        x.name.assign((const char*)c + 46, nl);
        for (size_t q = 46 + nl; q + 4 <= 46 + nl + xl;) {
            if (le16(c + q) == 0x0001) { err = "it is a ZIP64 archive, which this reader does not take"; return false; }
            q += 4 + (size_t)le16(c + q + 2);
        }
        if (x.csize == 0xFFFFFFFFu || x.usize == 0xFFFFFFFFu || x.lho == 0xFFFFFFFFu) { err = "it is a ZIP64 archive, which this reader does not take"; return false; }
        if (le16(c + 34)) { err = "it is split into several parts"; return false; }
        x.dir = !x.name.empty() && (x.name.back() == '/' || x.name.back() == '\\');
        z.ents.push_back(x);
        p += 46 + nl + xl + cl;
    }
    z.cd_off = cd_off;
    return true;
}

/* Entry x's bytes: inflated (raw deflate, never past the size the directory
 * gives) and CRC-checked. */
static bool zip_read(Zip& z, const Ent& x, std::vector<uint8_t>& out, std::string& err)
{
    uint8_t h[30];
    if (!z.read_at(x.lho, h, 30) || le32(h) != 0x04034b50u) { err = "it is damaged (" + x.name + " has no local header)"; return false; }
    const size_t nl = le16(h + 26), xl = le16(h + 28);
    std::string nm(nl, '\0');
    if (nl && !z.read_at((uint64_t)x.lho + 30, &nm[0], nl)) { err = "it cannot be read"; return false; }
    if (nm != x.name || le16(h + 8) != x.method || ((le16(h + 6) ^ x.flags) & 1)) { err = "it is damaged (the entry " + x.name + " does not match the zip's own list)"; return false; }
    const uint64_t at = (uint64_t)x.lho + 30 + nl + xl;
    if (at + x.csize > z.cd_off) { err = "it is damaged (" + x.name + " runs into the zip's list)"; return false; }
    std::vector<uint8_t> in(x.csize);
    if (x.csize && !z.read_at(at, in.data(), x.csize)) { err = "cannot read " + x.name + " out of the zip"; return false; }
    if (x.method == 0) out.swap(in);
    else {
        out.assign(x.usize, 0);
        z_stream zs; memset(&zs, 0, sizeof zs);
        if (inflateInit2(&zs, -15) != Z_OK) { err = "zlib did not start"; return false; }
        zs.next_in = in.data(); zs.avail_in = (uInt)in.size();
        zs.next_out = out.data(); zs.avail_out = (uInt)out.size();
        const int rc = inflate(&zs, Z_FINISH);
        const bool ok = (rc == Z_STREAM_END || (rc == Z_OK && x.usize == 0)) && zs.total_out == x.usize;
        inflateEnd(&zs);
        if (!ok) { err = x.name + " is damaged in the zip (it does not unpack to its size)"; return false; }
    }
    if (out.size() != x.usize || (uint32_t)crc32(0, out.data(), (uInt)out.size()) != x.crc) { err = x.name + " is damaged in the zip (its CRC does not match)"; return false; }
    return true;
}

static std::string folder_from_zip(const std::string& zip)
{
    std::string b = fs::path(zip).filename().string();
    if (ends_i(b, ".zip")) b.resize(b.size() - 4);
    for (char& c : b) { const unsigned char u = (unsigned char)c; if (u < 0x20 || u > 0x7E || strchr("<>:\"|?*/\\;#=[],", c)) c = '_'; }
    while (!b.empty() && (b.back() == '.' || b.back() == ' ')) b.pop_back();
    while (!b.empty() && (b[0] == '.' || b[0] == ' ')) b.erase(0, 1);
    return b.empty() || !part_ok(b, nullptr) ? std::string("mod") : b;
}

struct Item { size_t ent; std::string rel; };
struct Plan { ZipResult r; std::vector<Item> items; std::string prefix; };

/* Everything decided before anything is written. */
static bool plan_zip(const std::string& zip, Zip& f, Plan& pl)
{
    ZipResult& r = pl.r;
    auto fail = [&](const std::string& e) { r.err = e; r.ok = false; return false; };
    if (!zip_open(zip, f, r.err)) return false;
    struct N { size_t k; std::string rel; };
    std::vector<N> names;
    std::set<std::string> files_l, dirs_l;
    for (size_t k = 0; k < f.ents.size(); k++) {
        const Ent& x = f.ents[k];
        std::string nm = x.name, rel, why;
        if (x.dir) nm.pop_back();
        if (!safe_rel(nm, rel, &why)) {
            std::string shown;
            for (char c : x.name) shown += ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E) ? '?' : c;
            return fail("it has an entry named \"" + shown + "\": " + why);
        }
        const std::string l = lower(rel);
        if (x.dir) { dirs_l.insert(l); continue; }
        if (!files_l.insert(l).second) return fail("it has two files named " + rel);
        for (size_t q = l.find('/'); q != std::string::npos; q = l.find('/', q + 1)) dirs_l.insert(l.substr(0, q));
        names.push_back({ k, rel });
    }
    for (const std::string& l : files_l) if (dirs_l.count(l)) return fail("it has a file and a folder both named " + l);
    for (const N& n : names)
        if (in_list(ext_of(n.rel), kProgram, sizeof kProgram / sizeof kProgram[0])) return fail("contains a program, not a mod (" + n.rel + ")");
    uint64_t total = 0;
    for (const N& n : names) {
        const Ent& x = f.ents[n.k];
        if ((x.flags & 0x41) || x.method == 99) return fail("it is password-protected (encrypted)");
        if (x.method != 0 && x.method != 8) return fail("it uses a compression method this reader does not know (" + n.rel + ")");
        if (x.usize > kMaxFile) return fail(n.rel + " is bigger than 512 MB");
        if ((x.method == 0 && x.csize != x.usize) || (x.method == 8 && (uint64_t)x.csize > (uint64_t)x.usize + x.usize / 64 + 65536))
            return fail("it is damaged (" + n.rel + " does not add up)");
        total += x.usize;
    }
    if (total > kMaxTotal) return fail("it unpacks to more than 2 GB");
    std::vector<size_t> mj;
    for (size_t i = 0; i < names.size(); i++) {
        const std::string& rel = names[i].rel;
        const size_t s = rel.find_last_of('/');
        if (ieq(s == std::string::npos ? rel : rel.substr(s + 1), "mod.json") && std::count(rel.begin(), rel.end(), '/') <= 1) mj.push_back(i);
    }
    if (mj.empty()) return fail("it has no mod.json at the top or one folder down: not a mod in the Mod Manager's format");
    if (mj.size() > 1) return fail("it holds more than one mod: unzip it into the mods folder yourself");
    const std::string mjrel = names[mj[0]].rel;
    pl.prefix = mjrel.size() > 8 ? mjrel.substr(0, mjrel.size() - 8) : std::string();
    r.folder = pl.prefix.empty() ? folder_from_zip(zip) : pl.prefix.substr(0, pl.prefix.size() - 1);
    if (!safe_name(r.folder) || r.folder.find_first_of(";#=[],") != std::string::npos) return fail("its folder name " + r.folder + " cannot be used");
    /* mod.json: names the game */
    std::vector<uint8_t> mjb;
    std::string e2;
    if (!zip_read(f, f.ents[names[mj[0]].k], mjb, e2)) return fail(e2);
    if (mjb.size() > kMaxJson) return fail("its mod.json is over 1 MB");
    {
        std::string t((const char*)mjb.data(), mjb.size());
        if (t.compare(0, 3, "\xEF\xBB\xBF") == 0) t.erase(0, 3);
        J j; JP p(t);
        if (!p.val(j) || j.t != J::Obj) return fail("its mod.json is not valid JSON");
        const std::string g = game_key(j.str("game"));
        if (g.empty()) return fail("its mod.json does not name the game");
        if (g != "inf2") return fail(g == "inf1" ? "made for inFAMOUS, not inFAMOUS 2" : g == "fob" ? "made for Festival of Blood, not inFAMOUS 2" : "made for another game");
        r.name = j.str("name", r.folder);
    }
    for (const N& n : names) {
        if (pl.prefix.size() && lower(n.rel).compare(0, pl.prefix.size(), lower(pl.prefix))) { r.left_out++; continue; }   /* outside the mod's folder */
        if (!in_list(ext_of(n.rel), kModExt, sizeof kModExt / sizeof kModExt[0])) { r.left_out++; continue; }
        pl.items.push_back({ n.k, n.rel.substr(pl.prefix.size()) });
        r.bytes += f.ents[n.k].usize;
    }
    r.files = (int)pl.items.size();
    return true;
}

ZipResult zip_check(const std::string& zip)
{
    Zip f; Plan pl;
    if (!plan_zip(zip, f, pl)) { pl.r.ok = false; return pl.r; }
    pl.r.ok = true;
    return pl.r;
}

static int s_tmp_n;
ZipResult zip_install(const std::string& zip, const std::string& mods_dir, bool replace)
{
    Zip f; Plan pl;
    if (!plan_zip(zip, f, pl)) { pl.r.ok = false; return pl.r; }
    ZipResult r = pl.r;
    std::error_code ec;
    const fs::path mods(mods_dir), dest = mods / r.folder;
    r.exists = fs::exists(dest, ec);
    if (r.exists && !replace) { r.ok = false; r.err = "mods/" + r.folder + " is already there"; return r; }
    if (r.exists && is_link(dest)) { r.ok = false; r.err = "mods/" + r.folder + " is a link; not replaced"; return r; }
    fs::create_directories(mods, ec);
    const std::string tag = std::to_string((long)getpid()) + "-" + std::to_string(++s_tmp_n);
    const fs::path tmp = mods / (".installing-" + tag);
    auto cleanup = [&](const fs::path& p) { std::error_code e; if (p.parent_path() == mods && !is_link(p)) fs::remove_all(p, e); };
    for (const Item& it : pl.items) {
        std::vector<uint8_t> d; std::string err;
        if (!zip_read(f, f.ents[it.ent], d, err)) { cleanup(tmp); r.ok = false; r.err = err; return r; }
        const fs::path out = tmp / it.rel;
        fs::create_directories(out.parent_path(), ec);
        FILE* o = fopen(out.string().c_str(), "wb");
        if (!o || (!d.empty() && fwrite(d.data(), 1, d.size(), o) != d.size())) { if (o) fclose(o); cleanup(tmp); r.ok = false; r.err = "cannot write " + out.string(); return r; }
        fclose(o);
    }
    fs::create_directories(tmp, ec);
    fs::path old;
    if (r.exists) {   /* the old one stays until the new one is in place */
        old = mods / (".replaced-" + tag);
        fs::rename(dest, old, ec);
        if (ec) { cleanup(tmp); r.ok = false; r.err = "cannot move the old mods/" + r.folder + " aside"; return r; }
    }
    fs::rename(tmp, dest, ec);
    if (ec) {
        if (!old.empty()) fs::rename(old, dest, ec);
        cleanup(tmp);
        r.ok = false; r.err = "cannot put the mod in place"; return r;
    }
    if (!old.empty()) cleanup(old);
    r.ok = true;
    fprintf(stderr, "[mods] zip: %s -> mods/%s (%d files, %d left out, %llu bytes)\n", zip.c_str(), r.folder.c_str(),
            r.files, r.left_out, (unsigned long long)r.bytes);
    return r;
}

bool uninstall(const std::string& mods_dir, const std::string& dir, std::string& err)
{
    if (dir.empty() || dir[0] == '.' || dir.find('/') != std::string::npos || dir.find('\\') != std::string::npos) { err = "not a mod folder"; return false; }
    const fs::path p = fs::path(mods_dir) / dir;
    std::error_code ec;
    if (!fs::is_directory(p, ec) || is_link(p)) { err = "not a mod folder"; return false; }
    fs::remove_all(p, ec);
    if (ec) { err = "cannot remove it: " + ec.message(); return false; }
    fprintf(stderr, "[mods] removed mods/%s\n", dir.c_str());
    return true;
}

}  // namespace modfmt
