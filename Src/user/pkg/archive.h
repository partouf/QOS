#pragma once

// A package's archive (.tar.gz) unpacked, each file to its place (the
// package's directory, a system file's place): read from
// pkg's /tmp a piece at a time, inflated by zlib (lib/libz.so) and read
// by TarReader as it comes, so the archive is held once (in /tmp) and
// never whole in the program's own memory. Each file goes to
// PATH.pkgnew beside its place first; only when every file of the
// manifest arrived with its size and SHA-256, and nothing else did, are
// they renamed into place (and marked executable where the manifest says).
// A failure leaves no .pkgnew file and the old files as they were.

#include "manifest.h"

#include <expected>
#include <map>
#include <string>
#include <string_view>

namespace pkg::archive {

// Where each file of the manifest (by its path) goes, from the root
using Places = std::map<std::string, std::string>;

std::expected<void, std::string> unpack(std::string_view archive_path, const Manifest &manifest, const Places &places);

} // namespace pkg::archive
