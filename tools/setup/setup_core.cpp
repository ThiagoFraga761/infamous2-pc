#include "setup_core.hpp"

#include "fsutil.hpp"
#include "iso.hpp"
#include "sha256.hpp"

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace setup {

using namespace fs;

const char *const kExpectEboot = "bd4569d249e901449f2e0f6e3a289387af48cb02f637ba8ef950c13c5eb8c2a0";

namespace {

bool has_flag(const std::string &flags, const char *f) {
    std::string needle = std::string(" ") + f + " ";
    return (" " + flags + " ").find(needle) != std::string::npos;
}

long long meminfo_mb(const std::string &text, const char *key) {
    size_t at = text.find(key);
    if (at == std::string::npos) return 0;
    return atoll(text.c_str() + at + strlen(key)) / 1024;
}

}  // namespace

std::string json_escape(const std::string &s) {
    std::string o;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        bool valid = n != 0 && i + n <= s.size();
        for (size_t k = 1; valid && k < n; k++) valid = ((unsigned char)s[i + k] & 0xC0) == 0x80;
        if (!valid) { o += "\\ufffd"; i++; continue; }
        if (n > 1) { o.append(s, i, n); i += n; continue; }
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
                else o += (char)c;
        }
        i++;
    }
    return o;
}

std::string sha256_hex_file(const std::string &path) { return sha256_file(path); }

const char *status_name(GameStatus s) {
    switch (s) {
        case GameStatus::Ok: return "ok";
        case GameStatus::NotFound: return "not-found";
        case GameStatus::Encrypted: return "encrypted";
        case GameStatus::WrongVersion: return "wrong-version";
        case GameStatus::Unsupported: return "unsupported";
        case GameStatus::Image: return "image";
    }
    return "?";
}

Hardware detect_hardware(const std::string &disk_path) {
    Hardware hw;
    std::string cpuinfo = read_all("/proc/cpuinfo", 1 << 20);
    std::string flags;
    {
        std::istringstream in(cpuinfo);
        std::string line;
        while (std::getline(in, line)) {
            size_t c = line.find(':');
            if (c == std::string::npos) continue;
            std::string key = line.substr(0, c);
            key.erase(key.find_last_not_of(" \t") + 1);
            std::string val = c + 2 <= line.size() ? line.substr(c + 2) : "";
            if (key == "model name" && hw.cpu_model.empty()) hw.cpu_model = val;
            if (key == "flags" && flags.empty()) flags = val;
        }
    }
    hw.threads = (int)sysconf(_SC_NPROCESSORS_ONLN);
    hw.fma = has_flag(flags, "fma");
    hw.avx2 = has_flag(flags, "avx2");
    hw.avx512 = has_flag(flags, "avx512f") && has_flag(flags, "avx512dq") &&
                has_flag(flags, "avx512bw") && has_flag(flags, "avx512vl");
    if (hw.avx512) hw.spu_march = "x86-64-v4";
    else if (hw.avx2 && hw.fma) hw.spu_march = "x86-64-v3";

    std::string mem = read_all("/proc/meminfo", 1 << 16);
    hw.ram_total_mb = meminfo_mb(mem, "MemTotal:");
    hw.ram_avail_mb = meminfo_mb(mem, "MemAvailable:");

    struct statvfs sv;
    std::string probe = disk_path.empty() ? "." : disk_path;
    if (probe[0] != '/') {
        char cwd[4096];
        probe = getcwd(cwd, sizeof cwd) ? join(cwd, probe.c_str()) : "/";
    }
    while (probe.size() > 1 && !is_dir(probe)) {
        size_t cut = probe.find_last_of('/');
        probe = cut == std::string::npos || cut == 0 ? "/" : probe.substr(0, cut);
    }
    if (statvfs(probe.c_str(), &sv) == 0) hw.disk_free_mb = (long long)sv.f_bavail * (long long)sv.f_frsize / (1024 * 1024);

    if (void *h = dlopen("libvulkan.so.1", RTLD_LAZY | RTLD_LOCAL)) {
        hw.vulkan_loader = true;
        dlclose(h);
    }
    for (const std::string &card : list_dir("/sys/class/drm")) {
        if (card.compare(0, 4, "card") != 0 || card.find('-') != std::string::npos) continue;
        std::string v = read_all("/sys/class/drm/" + card + "/device/vendor", 32);
        if (v.compare(0, 2, "0x") != 0) continue;
        unsigned long id = strtoul(v.c_str(), nullptr, 16);
        std::string name = id == 0x10de ? "nvidia" : id == 0x1002 ? "amd" : id == 0x8086 ? "intel" : "other";
        bool discrete = name == "nvidia" || name == "amd";
        if (hw.gpu_vendor.empty() || (discrete && hw.gpu_vendor != "nvidia" && hw.gpu_vendor != "amd")) hw.gpu_vendor = name;
    }

    bool low = hw.threads < Limits::kLowEndThreads || hw.ram_total_mb < Limits::kLowEndRamMB || hw.spu_march.empty();
    hw.preset = low ? "low-end" : "standard";

    if (!hw.vulkan_loader) hw.problems.push_back({true, "libvulkan.so.1 not found: install the Vulkan loader and your GPU's Vulkan driver"});
    if (hw.disk_free_mb >= 0 && hw.disk_free_mb < Limits::kMinDiskMB)
        hw.problems.push_back({true, "only " + std::to_string(hw.disk_free_mb) + " MB free on the target disk, " + std::to_string(Limits::kMinDiskMB) + " MB needed"});
    if (hw.ram_avail_mb < Limits::kBuildRamMB)
        hw.problems.push_back({false, "only " + std::to_string(hw.ram_avail_mb) + " MB of RAM free; the build wants " + std::to_string(Limits::kBuildRamMB) + " MB (close other programs)"});
    if (hw.spu_march.empty())
        hw.problems.push_back({false, "no AVX2+FMA: the hand-written SPU jobs build for the baseline x86-64 and run slower"});
    return hw;
}

GameCheck check_game(const std::string &path, const std::string &expect) {
    GameCheck g;
    if (ends_with(path, ".pkg")) {
        g.status = GameStatus::Unsupported;
        g.message = "PSN packages (.pkg) are not read yet; use the game folder or an .iso";
        return g;
    }
    if (ends_with(path, ".iso")) {
        IsoImage img;
        std::string err;
        if (!img.open(path, err)) { g.message = err; return g; }
        const IsoEntry *sfo = img.find("PS3_GAME/PARAM.SFO");
        std::string head;
        if (!sfo || !img.read_head(*sfo, 1 << 16, head, err)) { g.message = "no PS3_GAME/PARAM.SFO in the image"; return g; }
        if (img.looks_encrypted()) {
            g.status = GameStatus::Encrypted;
            g.message = "raw encrypted disc image; it needs its disc key, which this version cannot use";
            return g;
        }
        g.root = path;
        g.param_sfo_ok = head.find("BCUS98125") != std::string::npos;
        g.status = g.param_sfo_ok ? GameStatus::Image : GameStatus::WrongVersion;
        g.message = g.param_sfo_ok ? "disc image of BCUS98125; import it to extract and decrypt" : "the image is not BCUS98125";
        return g;
    }
    std::string elf;
    if (is_file(path)) {
        if (!ends_with(path, "eboot.elf")) { g.message = path + " is not an EBOOT.elf"; return g; }
        elf = path;
        g.root = path;
    } else if (is_dir(path)) {
        std::vector<std::string> cands = {path, join(path, "BCUS98125")};
        for (const std::string &n : list_dir(path)) cands.push_back(join(path, n.c_str()));
        std::string usr, sfo;
        for (const std::string &c : cands) {
            if (is_dir(join(c, "PS3_GAME/USRDIR"))) { g.root = c; usr = join(c, "PS3_GAME/USRDIR"); sfo = join(c, "PS3_GAME/PARAM.SFO"); break; }
            if (c == path && is_dir(join(c, "USRDIR"))) { g.root = c; usr = join(c, "USRDIR"); sfo = join(c, "PARAM.SFO"); break; }
        }
        if (usr.empty()) { g.message = "no PS3_GAME/USRDIR under " + path; return g; }
        if (is_file(sfo)) g.param_sfo_ok = read_all(sfo, 1 << 16).find("BCUS98125") != std::string::npos;
        std::string bin;
        for (const std::string &n : list_dir(usr)) {
            if (ends_with(n, "eboot.elf") && n.size() == 9) elf = join(usr, n.c_str());
            if (ends_with(n, "eboot.bin") && n.size() == 9) bin = join(usr, n.c_str());
        }
        if (elf.empty()) {
            if (!bin.empty()) {
                g.status = GameStatus::Encrypted;
                g.message = "only the encrypted EBOOT.BIN is there; EBOOT.elf (decrypted) is needed";
            } else {
                g.message = "no EBOOT.elf or EBOOT.BIN in " + usr;
            }
            return g;
        }
    } else {
        g.message = path + " does not exist";
        return g;
    }
    g.eboot = elf;
    g.sha256 = sha256_file(elf);
    if (g.sha256.empty()) { g.message = "cannot read " + elf; return g; }
    if (g.sha256 != expect) {
        g.status = GameStatus::WrongVersion;
        g.message = "EBOOT.elf is not the BCUS98125 version 01.00 executable (sha256 " + g.sha256 + ")";
        return g;
    }
    g.status = GameStatus::Ok;
    g.message = "BCUS98125 01.00, sha256 ok";
    return g;
}

namespace {

// 0: curl exit status; -1: could not run or wait.
int run_curl(const std::string &url, const std::string &part, bool resume) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (resume)
            execlp("curl", "curl", "--fail", "--location", "--silent", "--show-error", "--retry", "3",
                   "--proto", "=https", "-C", "-", "-o", part.c_str(), url.c_str(), (char *)nullptr);
        else
            execlp("curl", "curl", "--fail", "--location", "--silent", "--show-error", "--retry", "3",
                   "--proto", "=https", "-o", part.c_str(), url.c_str(), (char *)nullptr);
        _exit(127);
    }
    int st = 0;
    pid_t w;
    while ((w = waitpid(pid, &st, 0)) < 0 && errno == EINTR) {}
    if (w < 0 || !WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}

}  // namespace

Fetch fetch_verified(const std::string &url, const std::string &sha, const std::string &dest) {
    Fetch r;
    if (url.compare(0, 8, "https://") != 0) { r.message = "only https:// URLs are fetched"; return r; }
    if (sha.size() != 64 || sha.find_first_not_of("0123456789abcdef") != std::string::npos) {
        r.message = "sha256 must be 64 lowercase hex digits";
        return r;
    }
    size_t cut = dest.find_last_of('/');
    if (cut != std::string::npos && cut > 0 && !mkdirs(dest.substr(0, cut))) { r.message = "cannot create the folder for " + dest; return r; }

    std::string lock = dest + ".lock";
    int lfd = open(lock.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB) != 0) {
        if (lfd >= 0) close(lfd);
        r.message = "another download of " + dest + " is already running";
        return r;
    }
    struct Unlock {
        int fd; std::string path;
        ~Unlock() { unlink(path.c_str()); close(fd); }
    } unlock{lfd, lock};

    std::string part = dest + ".part";
    int rc = run_curl(url, part, true);
    if (rc == 33 || rc == 36) {  // the server refused the range: start over
        unlink(part.c_str());
        rc = run_curl(url, part, false);
    }
    if (rc != 0) {
        if (rc == 127) r.message = "curl is not installed";
        else r.message = "download failed (curl exit " + std::to_string(rc) + ")";
        return r;
    }
    std::string got = sha256_file(part);
    if (got != sha) {
        unlink(part.c_str());
        r.message = "sha256 mismatch: got " + got + ", expected " + sha + "; the partial file was removed";
        return r;
    }
    if (rename(part.c_str(), dest.c_str()) != 0) { r.message = "cannot move the file into place"; return r; }
    r.ok = true;
    r.message = "downloaded and verified: " + dest;
    return r;
}

bool init_layout(const std::string &dir, const Hardware &hw, std::string &err) {
    static const char *const sub[] = {"game", "user", "mods", "cache", "logs"};
    if (!mkdirs(dir)) { err = "cannot create " + dir; return false; }
    for (const char *s : sub)
        if (!mkdirs(join(dir, s))) { err = std::string("cannot create ") + s; return false; }
    std::string tmp = join(dir, "setup.json.tmp");
    {
        std::ofstream f(tmp);
        if (!f) { err = "cannot write " + tmp; return false; }
        f << "{\n  \"schema\": 1,\n  \"preset\": \"" << hw.preset << "\",\n  \"spu_march\": \""
          << json_escape(hw.spu_march) << "\",\n  \"threads\": " << hw.threads << "\n}\n";
        if (!f.good()) { err = "write failed for " + tmp; return false; }
    }
    if (rename(tmp.c_str(), join(dir, "setup.json").c_str()) != 0) { err = "cannot replace setup.json"; return false; }
    return true;
}

}  // namespace setup
