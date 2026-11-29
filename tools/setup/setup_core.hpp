#pragma once
#include <string>
#include <vector>

// Setup core: everything the installer does that is not a window. The CLI in
// setup_cli.cpp and, later, the ImGui front end both call these.

namespace setup {

// One named bound in one place.
struct Limits {
    static constexpr long long kBuildRamMB = 14 * 1024;   // free RAM the build wants
    static constexpr long long kMinDiskMB = 12 * 1024;    // game copy + lift + build
    static constexpr int kLowEndThreads = 8;
    static constexpr long long kLowEndRamMB = 12 * 1024;
};

struct Problem {
    bool blocking;
    std::string text;
};

struct Hardware {
    std::string cpu_model;
    int threads = 0;
    long long ram_total_mb = 0;
    long long ram_avail_mb = 0;
    long long disk_free_mb = -1;      // -1: path not readable
    bool avx2 = false, fma = false, avx512 = false;
    std::string spu_march;            // x86-64-v4, x86-64-v3 or "" (baseline)
    bool vulkan_loader = false;
    std::string gpu_vendor;           // nvidia, amd, intel, other or ""
    std::string preset;               // standard or low-end
    std::vector<Problem> problems;
};

enum class GameStatus { Ok, NotFound, Encrypted, WrongVersion, Unsupported, Image };

struct GameCheck {
    GameStatus status = GameStatus::NotFound;
    std::string root;      // folder that holds PS3_GAME
    std::string eboot;     // the EBOOT.elf that was hashed
    std::string sha256;
    std::string message;
    bool param_sfo_ok = false;
};

struct Fetch {
    bool ok = false;
    std::string message;
};

Hardware detect_hardware(const std::string &disk_path);
GameCheck check_game(const std::string &path, const std::string &expect_sha256);
Fetch fetch_verified(const std::string &url, const std::string &sha256, const std::string &dest);
bool init_layout(const std::string &dir, const Hardware &hw, std::string &err);

const char *status_name(GameStatus s);
std::string sha256_hex_file(const std::string &path);
// BCUS98125 01.00 EBOOT.elf
extern const char *const kExpectEboot;

std::string json_escape(const std::string &s);

}  // namespace setup
