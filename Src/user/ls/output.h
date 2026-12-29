// ls's lines
#pragma once

#include "listing.h"
#include "options.h"

#include <cstdint>
#include <span>
#include <string>

namespace ls::output {

// size as ls -h writes it: in K, M, G, T (powers of 1024), rounded up, one
// decimal below 10 ("1.5K", "14K", "99K"); below 1024 the bytes
std::string human_size(std::uint64_t size);

// One line for each item: its name (and the mark -F or -p asks for), or
// with -l "TYPE PERMISSIONS CLEARANCE SIZE TIME NAME": type '-' a file, 'd' a
// directory, 'l' a link, 'c' a device (/dev); the permissions for this
// program: r always, w if its clearance may change it (fs.h: the file's clearance
// is this program's or a higher number; never a core file; for a
// directory: entries may be made and removed in it), x for a program or a
// directory; the owning clearance (0 ... 9,
// Docs/FileSys.txt), or for a file on ext4 its own mode, uid and gid
// ("-rwxr-xr-x 1000 1000"), which QOS shows but doesn't go by; the size in bytes ('-' for a directory; -h); when it
// was last written, "2026-12-23 21:05" in UTC (QOS has no time zone), '-'
// where no time is kept (the QOS volume, devices); a link's
// name followed by " -> " and its target.
void print(std::span<const listing::Item> items, const options::Options &options);

} // namespace ls::output
