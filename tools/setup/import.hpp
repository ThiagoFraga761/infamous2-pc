#pragma once
#include "decrypt.hpp"
#include "iso.hpp"

#include <functional>
#include <string>

namespace setup {

struct ImportOptions {
    std::string source;        // game folder, or a .iso
    std::string game_dir;      // the portable folder's game/
    std::string expect_sha256; // hash of the decrypted EBOOT.elf
    DecryptOptions decrypt;
    Progress progress;                                   // bytes of the copy/extract step
    std::function<void(const std::string &)> stage;      // "copying", "decrypting", ...
};

struct ImportResult {
    bool ok = false;
    std::string message;
    std::string eboot;         // game_dir/PS3_GAME/USRDIR/EBOOT.elf when ok
};

// Folder or .iso in, a verified game_dir/PS3_GAME with a decrypted EBOOT.elf out.
ImportResult import_game(const ImportOptions &opt);

}  // namespace setup
