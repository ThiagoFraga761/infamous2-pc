#include "iso.hpp"

#include "fsutil.hpp"

#include <cstdio>
#include <cstring>
#include <unordered_set>

namespace setup {

namespace {

constexpr uint32_t kSector = 2048;
constexpr int kMaxDepth = 32;
constexpr size_t kMaxEntries = 500000;
constexpr uint32_t kMaxDirBytes = 64u << 20;
constexpr uint64_t kMaxTotalDirBytes = 256ull << 20;

uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// A name from the image must never be able to leave the destination folder.
bool safe_name(const std::string &n) {
    if (n.empty() || n == "." || n == "..") return false;
    return n.find('/') == std::string::npos && n.find('\\') == std::string::npos &&
           n.find('\0') == std::string::npos;
}

std::string ucs2be_to_utf8(const uint8_t *p, size_t bytes) {
    std::string o;
    for (size_t i = 0; i + 1 < bytes; i += 2) {
        uint32_t c = p[i] << 8 | p[i + 1];
        if (c >= 0xD800 && c < 0xE000) c = '_';
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) { o += (char)(0xC0 | c >> 6); o += (char)(0x80 | (c & 0x3F)); }
        else { o += (char)(0xE0 | c >> 12); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
    }
    return o;
}

std::string lower(std::string s) {
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

}  // namespace

IsoImage::~IsoImage() {
    if (f_) fclose(f_);
}

bool IsoImage::read_at(uint64_t off, void *buf, size_t n) {
    if (off + n > size_) return false;
    if (fseeko(f_, (off_t)off, SEEK_SET) != 0) return false;
    return fread(buf, 1, n, f_) == n;
}

bool IsoImage::open(const std::string &path, std::string &err) {
    f_ = fopen(path.c_str(), "rb");
    if (!f_) { err = "cannot open " + path; return false; }
    fseeko(f_, 0, SEEK_END);
    size_ = (uint64_t)ftello(f_);

    // Volume descriptors from sector 16; prefer Joliet (SVD with %/@ %/C %/E).
    uint8_t d[kSector];
    bool have_pvd = false;
    uint8_t pvd_root[34] = {0}, svd_root[34] = {0};
    for (uint32_t s = 16; s < 16 + 32; s++) {
        if (!read_at((uint64_t)s * kSector, d, kSector)) break;
        if (memcmp(d + 1, "CD001", 5) != 0) break;
        if (d[0] == 255) break;
        if (d[0] == 1 && !have_pvd) { memcpy(pvd_root, d + 156, 34); have_pvd = true; }
        if (d[0] == 2 && d[88] == '%' && d[89] == '/' && (d[90] == '@' || d[90] == 'C' || d[90] == 'E')) {
            memcpy(svd_root, d + 156, 34);
            joliet_ = true;
        }
    }
    if (!have_pvd) { err = std::string(path) + " is not a disc image (no ISO 9660 volume)"; return false; }
    const uint8_t *root = joliet_ ? svd_root : pvd_root;
    std::unordered_set<uint32_t> seen;
    dir_bytes_ = 0;
    if (!walk(le32(root + 2), le32(root + 10), "", 0, seen, err)) return false;
    // Two entries that differ only in case would overwrite each other.
    std::unordered_set<std::string> names;
    for (const IsoEntry &e : entries_)
        if (!names.insert(lower(e.path)).second) { err = "duplicate name in the image: " + e.path; return false; }
    return true;
}

bool IsoImage::walk(uint32_t lba, uint32_t len, const std::string &prefix, int depth,
                    std::unordered_set<uint32_t> &seen, std::string &err) {
    if (depth > kMaxDepth) { err = "directories nested too deep"; return false; }
    if (len > kMaxDirBytes) { err = "directory too large"; return false; }
    if (!seen.insert(lba).second) return true;  // already walked: a loop or a hard link
    dir_bytes_ += len;
    if (dir_bytes_ > kMaxTotalDirBytes) { err = "directories too large"; return false; }
    std::vector<uint8_t> buf(len);
    if (len && !read_at((uint64_t)lba * kSector, buf.data(), len)) { err = "truncated image (directory)"; return false; }

    IsoEntry pending;
    bool in_multi = false;
    uint32_t pos = 0;
    while (pos < len) {
        uint8_t rl = buf[pos];
        if (rl == 0) { pos = (pos / kSector + 1) * kSector; continue; }
        if (rl < 34 || pos + rl > len) { err = "corrupt directory record"; return false; }
        const uint8_t *r = &buf[pos];
        pos += rl;
        uint8_t nl = r[32];
        if (33u + nl > rl) { err = "corrupt directory record name"; return false; }
        if (nl == 1 && (r[33] == 0 || r[33] == 1)) continue;  // "." and ".."

        std::string name = joliet_ ? ucs2be_to_utf8(r + 33, nl) : std::string((const char *)r + 33, nl);
        size_t semi = name.find(';');
        if (semi != std::string::npos) name.resize(semi);
        if (!joliet_ && !name.empty() && name.back() == '.') name.pop_back();
        if (!safe_name(name)) { err = "unsafe name in the image"; return false; }

        uint32_t eloc = le32(r + 2), elen = le32(r + 10);
        bool isdir = r[25] & 2, more = r[25] & 0x80;
        if ((uint64_t)eloc * kSector + elen > size_) { err = "truncated image (" + prefix + name + ")"; return false; }

        if (isdir) {
            if (entries_.size() >= kMaxEntries) { err = "too many entries"; return false; }
            IsoEntry e;
            e.path = prefix + name;
            e.dir = true;
            entries_.push_back(e);
            if (!walk(eloc, elen, prefix + name + "/", depth + 1, seen, err)) return false;
            continue;
        }
        if (!in_multi) {
            pending = IsoEntry();
            pending.path = prefix + name;
        } else if (pending.path != prefix + name) {
            err = "corrupt image: extents of different files mixed in " + prefix;
            return false;
        }
        pending.extents.push_back({eloc, elen});
        pending.size += elen;
        in_multi = more;
        if (!more) {
            if (entries_.size() >= kMaxEntries) { err = "too many entries"; return false; }
            entries_.push_back(pending);
        }
    }
    if (in_multi) { err = "corrupt image: a multi-extent file never ends in " + prefix; return false; }
    return true;
}

const IsoEntry *IsoImage::find(const std::string &path) const {
    std::string want = lower(path);
    for (const IsoEntry &e : entries_)
        if (lower(e.path) == want) return &e;
    return nullptr;
}

bool IsoImage::read_head(const IsoEntry &e, uint64_t max, std::string &out, std::string &err) {
    out.clear();
    for (const auto &x : e.extents) {
        uint64_t take = x.second;
        if (out.size() + take > max) take = max - out.size();
        std::string chunk(take, '\0');
        if (take && !read_at((uint64_t)x.first * kSector, &chunk[0], take)) { err = "truncated image"; return false; }
        out += chunk;
        if (out.size() >= max) break;
    }
    return true;
}

bool IsoImage::extract_file(const IsoEntry &e, const std::string &dest, uint64_t &done, uint64_t total,
                            const Progress &progress, std::string &err) {
    size_t cut = dest.find_last_of('/');
    if (cut != std::string::npos && cut > 0 && !fs::mkdirs(dest.substr(0, cut))) { err = "cannot create the folder for " + dest; return false; }
    std::string part = dest + ".part";
    FILE *o = fopen(part.c_str(), "wb");
    if (!o) { err = "cannot write " + part; return false; }
    std::vector<uint8_t> buf(4u << 20);
    bool ok = true;
    for (const auto &x : e.extents) {
        uint64_t left = x.second, off = (uint64_t)x.first * kSector;
        while (left && ok) {
            size_t n = left < buf.size() ? (size_t)left : buf.size();
            if (!read_at(off, buf.data(), n)) { err = "truncated image while reading " + e.path; ok = false; break; }
            if (fwrite(buf.data(), 1, n, o) != n) { err = "write failed (disk full?) for " + part; ok = false; break; }
            off += n; left -= n; done += n;
            if (progress && !progress(done, total)) { err = "cancelled"; ok = false; }
        }
        if (!ok) break;
    }
    if (ok && (fflush(o) != 0 || fsync(fileno(o)) != 0)) { err = "write failed for " + part; ok = false; }
    if (fclose(o) != 0 && ok) { err = "write failed for " + part; ok = false; }
    if (!ok) { unlink(part.c_str()); return false; }
    if (rename(part.c_str(), dest.c_str()) != 0) { unlink(part.c_str()); err = "cannot move " + part + " into place"; return false; }
    return true;
}

bool IsoImage::extract_tree(const std::string &prefix, const std::string &dest_root,
                            const Progress &progress, std::string &err) {
    std::string p = lower(prefix);
    uint64_t total = 0, done = 0;
    for (const IsoEntry &e : entries_)
        if (!e.dir && lower(e.path).compare(0, p.size(), p) == 0) total += e.size;
    bool any = false;
    for (const IsoEntry &e : entries_) {
        if (lower(e.path).compare(0, p.size(), p) != 0) continue;
        any = true;
        std::string dest = fs::join(dest_root, e.path);
        if (e.dir) {
            if (!fs::mkdirs(dest)) { err = "cannot create " + dest; return false; }
            continue;
        }
        if (!extract_file(e, dest, done, total, progress, err)) return false;
    }
    if (!any) { err = "nothing under " + prefix + " in the image"; return false; }
    return true;
}

bool IsoImage::looks_encrypted() {
    // A readable PARAM.SFO starts with "\0PSF"; on a raw encrypted copy the
    // file data is ciphertext (and 3k3y images carry a marker in sector 0).
    uint8_t s0[2 * kSector];
    if (read_at(0, s0, sizeof s0) && memcmp(s0 + 0xF70, "Encrypted 3K", 12) == 0) return true;
    const IsoEntry *e = find("PS3_GAME/PARAM.SFO");
    if (!e) return false;
    std::string head, err;
    if (!read_head(*e, 4, head, err) || head.size() < 4) return false;
    return memcmp(head.data(), "\0PSF", 4) != 0;
}

}  // namespace setup
