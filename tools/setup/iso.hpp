#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// Read-only ISO 9660 reader (Joliet names when the image has them; files over
// several extents are joined). Written from ECMA-119 and the Joliet
// supplementary-volume layout; no third-party code.
namespace setup {

struct IsoEntry {
    std::string path;                                       // "PS3_GAME/PARAM.SFO", no leading slash
    bool dir = false;
    uint64_t size = 0;
    std::vector<std::pair<uint32_t, uint32_t>> extents;     // (first sector, bytes)
};

// done, total bytes; return false to cancel.
using Progress = std::function<bool(uint64_t, uint64_t)>;

class IsoImage {
public:
    IsoImage() = default;
    ~IsoImage();
    IsoImage(const IsoImage &) = delete;
    IsoImage &operator=(const IsoImage &) = delete;

    bool open(const std::string &path, std::string &err);
    bool joliet() const { return joliet_; }
    const std::vector<IsoEntry> &entries() const { return entries_; }
    // Case-insensitive lookup.
    const IsoEntry *find(const std::string &path) const;
    // The first `max` bytes of a file.
    bool read_head(const IsoEntry &e, uint64_t max, std::string &out, std::string &err);
    // Write one file to `dest` (through dest + ".part"). `done` accumulates
    // across files so one Progress can span a whole extraction.
    bool extract_file(const IsoEntry &e, const std::string &dest, uint64_t &done, uint64_t total,
                      const Progress &progress, std::string &err);
    // Everything under `prefix` (e.g. "PS3_GAME/") into `dest_root`, keeping paths.
    bool extract_tree(const std::string &prefix, const std::string &dest_root,
                      const Progress &progress, std::string &err);
    // True when the volume looks like a raw encrypted PS3 disc copy.
    bool looks_encrypted();

private:
    bool read_at(uint64_t off, void *buf, size_t n);
    bool walk(uint32_t lba, uint32_t len, const std::string &prefix, int depth,
              std::unordered_set<uint32_t> &seen, std::string &err);

    FILE *f_ = nullptr;
    uint64_t size_ = 0;
    uint64_t dir_bytes_ = 0;
    bool joliet_ = false;
    std::vector<IsoEntry> entries_;
};

}  // namespace setup
