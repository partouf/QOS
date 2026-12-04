#pragma once

// Files on the build machine; "-" is stdin / stdout.

#include <span>
#include <string>
#include <vector>

namespace qosfs {

// Throws Error if the file can't be read.
std::vector<unsigned char> read_host_file(const std::string &path);

// Throws Error if the file can't be written.
void write_host_file(const std::string &path, std::span<const unsigned char> data);

} // namespace qosfs
