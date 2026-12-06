#pragma once

// Files on the disk for QKernel itself, through the module fs (QKernel,
// Src/cpp/kernel/files.cpp). Stage 2 only loads QKernel, mods/ata and
// mods/fs; once those two are installed, QKernel reads everything else
// through fs: the other modules (install_modules) and programs
// (programs::run). Boot processor only.

#include "qos/qos.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::files {

// Whether mods/fs is installed (its exports are found once, then kept)
QOS_CALL bool available();

// What fs::status / fs::entry fill in; false if not (or no fs)
QOS_CALL bool status(std::string_view path, ::fs::Entry &entry);
QOS_CALL bool entry(std::string_view directory, std::uint32_t index, ::fs::Entry &entry);

// The whole file at path, read into QKernel's file buffer (128KB: the
// largest program or module it loads); empty if it doesn't exist or can't be
// read. Valid until the next read_whole.
QOS_CALL std::span<const char> read_whole(std::string_view path);

} // namespace qos::files
