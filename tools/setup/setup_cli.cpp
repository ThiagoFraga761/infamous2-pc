#include "decrypt.hpp"
#include "fsutil.hpp"
#include "import.hpp"
#include "setup_core.hpp"

#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>

using namespace setup;

namespace {

int usage() {
    fputs(
        "usage: infamous2-setup <command> [options]\n"
        "  detect [--path DIR] [--json]          hardware, free disk at DIR (default .), preset\n"
        "  check-game PATH [--expect SHA] [--json]  validate the game folder or EBOOT.elf\n"
        "  fetch URL SHA256 DEST                 download over https, keep only if the hash matches\n"
        "  init DIR [--json]                     make the portable folder and its setup.json\n"
        "  import SRC --game DIR [--rpcs3 P] [--expect SHA]   folder or .iso -> verified DIR/PS3_GAME + EBOOT.elf\n"
        "  decrypt IN OUT [--rpcs3 P]            decrypted copy of an encrypted EBOOT.BIN\n"
        "  iso-ls ISO                            list the files of a disc image\n"
        "exit: 0 ok, 1 a check failed, 2 bad usage\n",
        stderr);
    return 2;
}

bool take(int &i, int argc, char **argv, const char *flag, std::string &out) {
    if (strcmp(argv[i], flag) != 0) return false;
    if (i + 1 >= argc) { fprintf(stderr, "%s needs a value\n", flag); out.clear(); return true; }
    out = argv[++i];
    return true;
}

void print_hw_json(const Hardware &hw) {
    printf("{\n  \"cpu\": \"%s\",\n  \"threads\": %d,\n  \"ram_total_mb\": %lld,\n  \"ram_avail_mb\": %lld,\n"
           "  \"disk_free_mb\": %lld,\n  \"avx2\": %s,\n  \"fma\": %s,\n  \"avx512\": %s,\n  \"spu_march\": \"%s\",\n"
           "  \"vulkan_loader\": %s,\n  \"gpu_vendor\": \"%s\",\n  \"preset\": \"%s\",\n  \"problems\": [",
           json_escape(hw.cpu_model).c_str(), hw.threads, hw.ram_total_mb, hw.ram_avail_mb, hw.disk_free_mb,
           hw.avx2 ? "true" : "false", hw.fma ? "true" : "false", hw.avx512 ? "true" : "false",
           json_escape(hw.spu_march).c_str(), hw.vulkan_loader ? "true" : "false",
           json_escape(hw.gpu_vendor).c_str(), hw.preset.c_str());
    for (size_t i = 0; i < hw.problems.size(); i++)
        printf("%s\n    {\"blocking\": %s, \"text\": \"%s\"}", i ? "," : "", hw.problems[i].blocking ? "true" : "false",
               json_escape(hw.problems[i].text).c_str());
    printf("%s]\n}\n", hw.problems.empty() ? "" : "\n  ");
}

int cmd_detect(int argc, char **argv) {
    std::string path = ".";
    bool json = false;
    for (int i = 0; i < argc; i++) {
        if (take(i, argc, argv, "--path", path)) { if (path.empty()) return 2; }
        else if (!strcmp(argv[i], "--json")) json = true;
        else return usage();
    }
    Hardware hw = detect_hardware(path);
    bool blocked = false;
    for (const Problem &p : hw.problems) blocked |= p.blocking;
    if (json) { print_hw_json(hw); return blocked ? 1 : 0; }
    printf("cpu       %s (%d threads)\n", hw.cpu_model.c_str(), hw.threads);
    printf("simd      avx2=%d fma=%d avx512=%d -> spu march '%s'\n", hw.avx2, hw.fma, hw.avx512, hw.spu_march.c_str());
    printf("ram       %lld MB total, %lld MB available\n", hw.ram_total_mb, hw.ram_avail_mb);
    printf("disk      %lld MB free at %s\n", hw.disk_free_mb, path.c_str());
    printf("gpu       %s, vulkan loader %s\n", hw.gpu_vendor.empty() ? "unknown" : hw.gpu_vendor.c_str(), hw.vulkan_loader ? "found" : "MISSING");
    printf("preset    %s\n", hw.preset.c_str());
    {
        std::vector<std::string> d = decrypt_providers(DecryptOptions());
        printf("decrypt   %s\n", d.empty() ? "none found (RPCS3 or its flatpak is needed)" : d[0].c_str());
    }
    for (const Problem &p : hw.problems) printf("%s %s\n", p.blocking ? "BLOCK" : "warn ", p.text.c_str());
    return blocked ? 1 : 0;
}

int cmd_check_game(int argc, char **argv) {
    if (argc < 1) return usage();
    std::string path = argv[0], expect = kExpectEboot;
    bool json = false;
    for (int i = 1; i < argc; i++) {
        if (take(i, argc, argv, "--expect", expect)) { if (expect.empty()) return 2; }
        else if (!strcmp(argv[i], "--json")) json = true;
        else return usage();
    }
    GameCheck g = check_game(path, expect);
    if (json) {
        printf("{\"status\": \"%s\", \"root\": \"%s\", \"eboot\": \"%s\", \"sha256\": \"%s\", \"param_sfo_ok\": %s, \"message\": \"%s\"}\n",
               status_name(g.status), json_escape(g.root).c_str(), json_escape(g.eboot).c_str(), g.sha256.c_str(),
               g.param_sfo_ok ? "true" : "false", json_escape(g.message).c_str());
    } else {
        printf("%s: %s\n", status_name(g.status), g.message.c_str());
        if (g.status == GameStatus::Ok && !g.param_sfo_ok) puts("note: PARAM.SFO does not say BCUS98125");
    }
    return g.status == GameStatus::Ok || g.status == GameStatus::Image ? 0 : 1;
}

int cmd_fetch(int argc, char **argv) {
    if (argc != 3) return usage();
    Fetch f = fetch_verified(argv[0], argv[1], argv[2]);
    fprintf(f.ok ? stdout : stderr, "%s\n", f.message.c_str());
    return f.ok ? 0 : 1;
}

int cmd_init(int argc, char **argv) {
    if (argc < 1) return usage();
    std::string dir = argv[0], err;
    Hardware hw = detect_hardware(dir);
    if (!init_layout(dir, hw, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    printf("portable folder ready: %s (preset %s)\n", dir.c_str(), hw.preset.c_str());
    return 0;
}

Progress make_progress() {
    static int last = -1;
    return [](uint64_t done, uint64_t total) {
        int pct = total ? (int)(done * 100 / total) : 100;
        if (pct != last && (isatty(2) || pct % 10 == 0)) {
            fprintf(stderr, isatty(2) ? "\r%3d%%" : "%d%%\n", pct);
            last = pct;
        }
        return true;
    };
}

int cmd_import(int argc, char **argv) {
    if (argc < 1) return usage();
    ImportOptions o;
    o.source = argv[0];
    o.expect_sha256 = kExpectEboot;
    for (int i = 1; i < argc; i++) {
        if (take(i, argc, argv, "--game", o.game_dir)) { if (o.game_dir.empty()) return 2; }
        else if (take(i, argc, argv, "--rpcs3", o.decrypt.rpcs3_path)) { if (o.decrypt.rpcs3_path.empty()) return 2; }
        else if (take(i, argc, argv, "--expect", o.expect_sha256)) { if (o.expect_sha256.empty()) return 2; }
        else return usage();
    }
    if (o.game_dir.empty()) return usage();
    o.progress = make_progress();
    o.stage = [](const std::string &s) { fprintf(stderr, "%s...\n", s.c_str()); };
    ImportResult r = import_game(o);
    if (isatty(2)) fputc('\n', stderr);
    fprintf(r.ok ? stdout : stderr, "%s\n", r.message.c_str());
    return r.ok ? 0 : 1;
}

int cmd_decrypt(int argc, char **argv) {
    if (argc < 2) return usage();
    DecryptOptions o;
    for (int i = 2; i < argc; i++) {
        if (take(i, argc, argv, "--rpcs3", o.rpcs3_path)) { if (o.rpcs3_path.empty()) return 2; }
        else return usage();
    }
    DecryptResult r = decrypt_file(argv[0], argv[1], o);
    fprintf(r.ok ? stdout : stderr, "%s\n", r.message.c_str());
    return r.ok ? 0 : 1;
}

int cmd_iso_ls(int argc, char **argv) {
    if (argc != 1) return usage();
    IsoImage img;
    std::string err;
    if (!img.open(argv[0], err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    for (const IsoEntry &e : img.entries()) printf("%s %12llu %s\n", e.dir ? "d" : "-", (unsigned long long)e.size, e.path.c_str());
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) return usage();
    fs::install_stop_handlers();
    std::string c = argv[1];
    if (c == "detect") return cmd_detect(argc - 2, argv + 2);
    if (c == "check-game") return cmd_check_game(argc - 2, argv + 2);
    if (c == "fetch") return cmd_fetch(argc - 2, argv + 2);
    if (c == "init") return cmd_init(argc - 2, argv + 2);
    if (c == "import") return cmd_import(argc - 2, argv + 2);
    if (c == "decrypt") return cmd_decrypt(argc - 2, argv + 2);
    if (c == "iso-ls") return cmd_iso_ls(argc - 2, argv + 2);
    return usage();
}
