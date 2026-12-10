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
// with -l "TYPE PERMISSIONS GROUP SIZE NAME": type '-' a file, 'd' a
// directory, 'l' a link, 'c' a device (/dev); the owner's permissions (r, -, and x for a program
// or a directory: QOS keeps no more); the owning group (0 ... 9,
// Docs/FileSys.txt); the size in bytes ('-' for a directory; -h); a link's
// name followed by " -> " and its target.
void print(std::span<const listing::Item> items, const options::Options &options);

} // namespace ls::output
