#pragma once

// Files on the disk for QKernel itself, through the module fs (QKernel,
// Src/cpp/kernel/loading/files.cpp). Stage 2 only loads QKernel and the modules
// that reach the disk; once those are installed, QKernel reads everything else
// through fs: the other modules (install_modules, whole, through a
// buffer) and programs (programs::run, a piece at a time: read). Boot
// processor only.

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
// entry's name into name, as much as fits (entry.name_length: the whole name's length)
QOS_CALL bool entry(std::string_view directory, std::uint32_t index, ::fs::Entry &entry, std::span<char> name);

// Up to buffer.size() bytes of the file at path from offset into buffer;
// how many (fewer at its end), ::fs::NO_SIZE if there is no such file or
// it can't be read (no fs: NO_SIZE)
QOS_CALL std::uint32_t read(std::string_view path, std::uint32_t offset, std::span<char> buffer);

// The whole file at path, read into QKernel's file buffer (WHOLE_MAX: the
// largest module it loads); empty if it doesn't exist, is bigger or can't
// be read. Valid until the next read_whole.
constexpr std::uint32_t WHOLE_MAX = 128 * 1024;
QOS_CALL std::span<const char> read_whole(std::string_view path);

} // namespace qos::files
