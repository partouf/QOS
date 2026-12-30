#pragma once
// A file's bytes and flags copied to another path (cp, and mv across
// volumes): see copy_file
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace filetools {

// What copy_file did besides the bytes
struct Copied {
	bool is_module_dropped;	// the source is a module, which this program's clearance may not mark
};

// The regular file at from (as fs takes paths) copied to to: a file there
// is overwritten (cut to nothing first), else one is made. Streamed in
// pieces, so of any size. The copy gets from's flags (EXECUTABLE; MODULE
// only where this program's clearance may set it), a new one its mode too,
// between file systems that keep one. The reason if it can't.
std::expected<Copied, std::string> copy_file(std::string_view from, std::string_view to);

// to, just made, gets from's mode (without set-user and set-group) and
// extra's bits, if both are on file systems that keep modes
void copy_mode(std::string_view from, std::string_view to, std::uint32_t extra = 0);

} // namespace filetools
