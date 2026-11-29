#pragma once
#include <string>

// SHA-256 of a file, lowercase hex. Empty string if the file cannot be read.
std::string sha256_file(const std::string &path);
// SHA-256 of a buffer, lowercase hex.
std::string sha256_bytes(const void *data, size_t len);
