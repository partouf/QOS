// Files on the build machine, read and written whole
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace qossign::host_files {

// The whole file; nullopt if it can't be read
std::optional<std::vector<std::uint8_t>> read(const std::string &path);

// Replace the file's contents: written to PATH.new and renamed over it (its
// mode kept); mode for a new file. False if not.
bool replace(const std::string &path, std::span<const std::uint8_t> bytes, unsigned mode = 0644);

// Whether something is at path
bool exists(const std::string &path);

} // namespace qossign::host_files
