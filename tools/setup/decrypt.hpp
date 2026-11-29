#pragma once
#include <atomic>
#include <string>
#include <vector>

// "Encrypted file in, decrypted file out." Providers are tried in order; a
// native decryptor can be added as one more provider without touching the
// callers. No key material lives in this repository.
namespace setup {

struct DecryptOptions {
    std::string rpcs3_path;   // explicit rpcs3 binary or AppImage; empty = look for one
    int timeout_s = 300;
    const std::atomic<bool> *cancel = nullptr;   // set to stop a running decryptor
};

struct DecryptResult {
    bool ok = false;
    std::string provider;
    std::string message;
};

// "already decrypted" input (starts with the ELF magic) is copied as is.
DecryptResult decrypt_file(const std::string &in, const std::string &out, const DecryptOptions &opt);

// Names of the providers usable on this machine, for the UI and `detect`.
std::vector<std::string> decrypt_providers(const DecryptOptions &opt);

}  // namespace setup
