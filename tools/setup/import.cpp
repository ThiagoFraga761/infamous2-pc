#include "import.hpp"

#include "fsutil.hpp"
#include "setup_core.hpp"

#include <sys/statvfs.h>
#include <unistd.h>

#include <cstdio>

namespace setup {

using namespace fs;

namespace {

constexpr long long kSlackMB = 1024;
constexpr int kMaxCopyDepth = 64;

long long tree_bytes(const std::string &p, int depth) {
    if (depth > kMaxCopyDepth) return 0;
    long long total = 0;
    for (const std::string &n : list_dir(p)) {
        std::string c = join(p, n);
        struct stat st;
        if (lstat(c.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) total += tree_bytes(c, depth + 1);
        else if (S_ISREG(st.st_mode)) total += st.st_size;
    }
    return total;
}

bool copy_one(const std::string &from, const std::string &to, uint64_t &done, uint64_t total,
              const Progress &progress, std::string &err) {
    long long have = file_size(to);
    long long want = file_size(from);
    if (have >= 0 && have == want) { done += (uint64_t)want; return true; }  // resumed copy
    FILE *i = fopen(from.c_str(), "rb");
    if (!i) { err = "cannot read " + from; return false; }
    std::string part = to + ".part";
    FILE *o = fopen(part.c_str(), "wb");
    if (!o) { fclose(i); err = "cannot write " + part; return false; }
    std::vector<char> buf(4u << 20);
    bool ok = true;
    size_t n;
    while (ok && (n = fread(buf.data(), 1, buf.size(), i)) > 0) {
        if (fwrite(buf.data(), 1, n, o) != n) { err = "write failed (disk full?) for " + part; ok = false; break; }
        done += n;
        if (progress && !progress(done, total)) { err = "cancelled"; ok = false; }
    }
    if (ok && ferror(i)) { err = "read failed for " + from; ok = false; }
    fclose(i);
    if (ok && (fflush(o) != 0 || fsync(fileno(o)) != 0)) { err = "write failed for " + part; ok = false; }
    if (fclose(o) != 0 && ok) { err = "write failed for " + part; ok = false; }
    if (!ok) { unlink(part.c_str()); return false; }
    if (rename(part.c_str(), to.c_str()) != 0) { unlink(part.c_str()); err = "cannot move " + part + " into place"; return false; }
    return true;
}

bool copy_tree(const std::string &from, const std::string &to, uint64_t &done, uint64_t total,
               const Progress &progress, int depth, std::string &err) {
    if (depth > kMaxCopyDepth) { err = "folders nested too deep"; return false; }
    if (!mkdirs(to)) { err = "cannot create " + to; return false; }
    for (const std::string &n : list_dir(from)) {
        std::string a = join(from, n), b = join(to, n);
        struct stat st;
        if (lstat(a.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) { if (!copy_tree(a, b, done, total, progress, depth + 1, err)) return false; }
        else if (S_ISREG(st.st_mode)) { if (!copy_one(a, b, done, total, progress, err)) return false; }
    }
    return true;
}

long long free_mb(const std::string &path) {
    std::string p = path;
    while (p.size() > 1 && !is_dir(p)) {
        size_t cut = p.find_last_of('/');
        p = cut == std::string::npos || cut == 0 ? "/" : p.substr(0, cut);
    }
    struct statvfs sv;
    if (statvfs(p.c_str(), &sv) != 0) return -1;
    return (long long)sv.f_bavail * (long long)sv.f_frsize / (1024 * 1024);
}

}  // namespace

ImportResult import_game(const ImportOptions &opt) {
    ImportResult r;
    auto stage = [&](const std::string &s) { if (opt.stage) opt.stage(s); };
    std::string usr = join(opt.game_dir, "PS3_GAME/USRDIR");
    std::string elf = join(usr, "EBOOT.elf");

    // Already imported and correct: nothing to do.
    if (is_file(elf) && sha256_hex_file(elf) == opt.expect_sha256) {
        r.ok = true; r.eboot = elf; r.message = "already imported";
        return r;
    }

    std::string err;
    if (is_symlink(join(opt.game_dir, "PS3_GAME")) || is_symlink(opt.game_dir)) {
        r.message = opt.game_dir + " (or its PS3_GAME) is a symlink; pick a real folder";
        return r;
    }
    bool is_iso = ends_with(opt.source, ".iso");
    if (!mkdirs(opt.game_dir)) { r.message = "cannot create " + opt.game_dir; return r; }

    if (is_iso) {
        IsoImage img;
        if (!img.open(opt.source, err)) { r.message = err; return r; }
        if (img.looks_encrypted()) {
            r.message = "this disc image is a raw encrypted copy; it needs its disc key, which this version cannot use. "
                        "Use the extracted game folder or a decrypted .iso";
            return r;
        }
        uint64_t total = 0;
        for (const IsoEntry &e : img.entries())
            if (!e.dir && e.path.size() >= 9 && ends_with(e.path.substr(0, 9), "ps3_game/")) total += e.size;
        long long mb = free_mb(opt.game_dir);
        if (mb >= 0 && (long long)(total >> 20) + kSlackMB > mb) {
            r.message = "not enough disk: " + std::to_string(mb) + " MB free, " + std::to_string((total >> 20) + kSlackMB) + " MB needed";
            return r;
        }
        stage("extracting the disc image");
        if (!img.extract_tree("PS3_GAME/", opt.game_dir, opt.progress, err)) { r.message = err; return r; }
    } else {
        GameCheck g = check_game(opt.source, "");
        std::string root = g.root;
        if (root.empty() || is_file(opt.source)) { r.message = g.message.empty() ? "no PS3_GAME in " + opt.source : g.message; return r; }
        std::string src = is_dir(join(root, "PS3_GAME")) ? join(root, "PS3_GAME") : root;
        uint64_t total = (uint64_t)tree_bytes(src, 0), done = 0;
        long long mb = free_mb(opt.game_dir);
        if (mb >= 0 && (long long)(total >> 20) + kSlackMB > mb) {
            r.message = "not enough disk: " + std::to_string(mb) + " MB free, " + std::to_string((total >> 20) + kSlackMB) + " MB needed";
            return r;
        }
        stage("copying the game");
        if (!copy_tree(src, join(opt.game_dir, "PS3_GAME"), done, total, opt.progress, 0, err)) { r.message = err; return r; }
    }

    if (!is_file(elf)) {
        std::string bin;
        for (const std::string &n : list_dir(usr))
            if (n.size() == 9 && ends_with(n, "eboot.bin")) bin = join(usr, n);
        if (bin.empty()) { r.message = "the game has no EBOOT.BIN or EBOOT.elf in " + usr; return r; }
        stage("decrypting the executable");
        DecryptResult d = decrypt_file(bin, elf, opt.decrypt);
        if (!d.ok) { r.message = d.message; return r; }
    }
    if (sha256_hex_file(elf) != opt.expect_sha256) {
        unlink(elf.c_str());
        r.message = "the decrypted EBOOT.elf is not BCUS98125 version 01.00 (this port is made for that exact version)";
        return r;
    }
    r.ok = true;
    r.eboot = elf;
    r.message = "imported";
    return r;
}

}  // namespace setup
