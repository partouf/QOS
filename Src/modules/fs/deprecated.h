#pragma once

// What programs built before 2026-12-29 (sizes and offsets of 32 bits)
// call, exported beside the functions of now so that they still run.
// Deprecated: not in qos/modules/fs.h, so nothing new is built against them.
// fs::size has the same name in both: to these programs a file of 4GB or
// more has only the low 32 bits of its size there.

#include "qos/modules/fs.h"

namespace fs {

[[deprecated("offsets are 64 bits")]] std::uint32_t read(std::string_view path, std::uint32_t offset, std::span<char> buffer);
[[deprecated("offsets are 64 bits")]] std::uint32_t write(std::string_view path, std::uint32_t offset, std::span<const char> data);
[[deprecated("sizes are 64 bits")]] bool truncate(std::string_view path, std::uint32_t size);

// fs::Entry as those programs have it: status and entry tell it by the
// size of the caller's buffer
struct [[deprecated("fs::Entry")]] Entry32 {
	Type type;
	std::uint32_t size;	// 0xFFFFFFFF: none, or 4GB - 1 and more
	std::uint32_t flags;
	std::uint32_t name_length;
	std::uint32_t clearance;
};

} // namespace fs
