#include "decrypt.hpp"

#include "fsutil.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace setup {

using namespace fs;

namespace {

const char *const kFlatpakId = "net.rpcs3.RPCS3";

bool is_elf(const std::string &path) {
    return read_all(path, 4) == std::string("\x7f" "ELF");
}

bool copy_file(const std::string &from, const std::string &to) {
    FILE *i = fopen(from.c_str(), "rb");
    if (!i) return false;
    FILE *o = fopen(to.c_str(), "wb");
    if (!o) { fclose(i); return false; }
    char buf[1 << 16];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof buf, i)) > 0)
        if (fwrite(buf, 1, n, o) != n) { ok = false; break; }
    ok = ok && !ferror(i);
    fclose(i);
    return fclose(o) == 0 && ok;
}

std::string home() {
    const char *h = getenv("HOME");
    return h ? h : "";
}

bool flatpak_rpcs3() {
    return run_process({"flatpak", "info", kFlatpakId}, 20) == 0;
}

std::string native_rpcs3(const DecryptOptions &opt) {
    if (!opt.rpcs3_path.empty()) return is_file(opt.rpcs3_path) ? opt.rpcs3_path : "";
    const char *path = getenv("PATH");
    std::string p = path ? path : "";
    size_t at = 0;
    while (at <= p.size()) {
        size_t e = p.find(':', at);
        if (e == std::string::npos) e = p.size();
        std::string cand = join(p.substr(at, e - at), "rpcs3");
        if (is_file(cand) && access(cand.c_str(), X_OK) == 0) return cand;
        at = e + 1;
    }
    return "";
}

// Decrypts `in` with `rpcs3 --no-gui --decrypt` inside `work` (RPCS3 writes
// the .elf next to the input), then copies the result to `out`.
DecryptResult via_rpcs3(const std::vector<std::string> &launch, const std::string &work,
                        const std::string &in, const std::string &out, const std::string &name, int timeout_s, const std::atomic<bool> *cancel) {
    DecryptResult r;
    r.provider = name;
    if (work.empty() || !is_dir(work)) { r.message = "cannot create a scratch folder"; return r; }
    std::string src = join(work, "in.BIN"), dst = join(work, "in.elf");
    if (!copy_file(in, src)) { remove_tree(work); r.message = "cannot copy " + in + " for decryption"; return r; }
    std::vector<std::string> argv = launch;
    argv.push_back("--no-gui");
    argv.push_back("--decrypt");
    argv.push_back(src);
    int rc = run_process(argv, timeout_s, false, cancel);
    if (rc == -2 && launch[0] == "flatpak") run_process({"flatpak", "kill", kFlatpakId}, 15);
    if (rc != 0 || !is_file(dst) || !is_elf(dst)) {
        remove_tree(work);
        r.message = rc == -2 ? (cancel && cancel->load() ? std::string("cancelled") : "RPCS3 took longer than " + std::to_string(timeout_s) + " s")
                             : "RPCS3 did not produce a decrypted file (exit " + std::to_string(rc) +
                                   "); it needs the PS3 firmware installed (File > Install Firmware)";
        return r;
    }
    std::string tmp_out = out + ".part";
    bool moved = copy_file(dst, tmp_out) && rename(tmp_out.c_str(), out.c_str()) == 0;
    if (!moved) unlink(tmp_out.c_str());
    remove_tree(work);
    if (!moved) { r.message = "cannot write " + out; return r; }
    r.ok = true;
    r.message = "decrypted with " + name;
    return r;
}

}  // namespace

std::vector<std::string> decrypt_providers(const DecryptOptions &opt) {
    std::vector<std::string> v;
    if (!native_rpcs3(opt).empty()) v.push_back("rpcs3");
    if (opt.rpcs3_path.empty() && flatpak_rpcs3()) v.push_back("rpcs3-flatpak");
    return v;
}

DecryptResult decrypt_file(const std::string &in, const std::string &out, const DecryptOptions &opt) {
    DecryptResult r;
    if (!is_file(in)) { r.message = "no such file: " + in; return r; }
    size_t cut = out.find_last_of('/');
    if (cut != std::string::npos && cut > 0 && !mkdirs(out.substr(0, cut))) { r.message = "cannot create the folder for " + out; return r; }
    if (is_elf(in)) {
        if (!copy_file(in, out)) { r.message = "cannot write " + out; return r; }
        r.ok = true;
        r.provider = "none";
        r.message = "already decrypted";
        return r;
    }
    if (read_all(in, 4) != std::string("SCE\0", 4)) {
        r.message = in + " is neither an ELF nor an encrypted PS3 executable (SELF)";
        return r;
    }
    const char *rt = getenv("XDG_RUNTIME_DIR");
    std::string tmp_base = rt && is_dir(rt) ? rt : "/tmp";
    std::string last = "no decryptor available: install RPCS3 (rpcs3 on PATH, or the net.rpcs3.RPCS3 flatpak) "
                       "with the PS3 firmware, or pass --rpcs3 <path>";

    std::string bin = native_rpcs3(opt);
    if (!bin.empty()) {
        r = via_rpcs3({bin}, make_temp_dir(tmp_base, "infamous2-setup"), in, out, "rpcs3", opt.timeout_s, opt.cancel);
        if (r.ok) return r;
        last = r.message;
    }
    if (opt.rpcs3_path.empty() && flatpak_rpcs3()) {
        // The sandbox only sees its own data folder.
        std::string work = make_temp_dir(home() + "/.var/app/" + kFlatpakId + "/data", "infamous2-setup");
        r = via_rpcs3({"flatpak", "run", kFlatpakId}, work, in, out, "rpcs3-flatpak", opt.timeout_s, opt.cancel);
        if (r.ok) return r;
        last = r.message;
    }
    r = DecryptResult();
    r.message = last;
    return r;
}

}  // namespace setup
