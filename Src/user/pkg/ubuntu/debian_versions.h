#pragma once

// Debian's versions, [EPOCH:]UPSTREAM[-REVISION], in dpkg's order (libsolv's
// for Debian: what the resolver uses): '~' before anything, the end too

#include <compare>
#include <string_view>

namespace pkg::ubuntu {

std::strong_ordering compare_debian_versions(std::string_view a, std::string_view b);

} // namespace pkg::ubuntu
