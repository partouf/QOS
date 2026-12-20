#pragma once

// The hosts file (etc/hosts), Linux's format: one address per line with
// its names,
//
//   # address  name  alias...
//   127.0.0.1  localhost
//   10.0.2.2   host gateway
//
// words separated by spaces or tabs, a '#' starts a comment to the end of
// the line. IPv6 lines (and anything that isn't an address) are skipped.
// Names compare without regard to case. Pure: reads text only.
//
//   for (std::string_view rest = text; !rest.empty();) {
//       const auto line = qos::posix::hosts_file::read_line(qos::posix::hosts_file::next_line(rest));
//       if (line && qos::posix::hosts_file::has_name(*line, "host")) { ... line->address ... }
//   }

#include "sockets/address_text.h"

#include <optional>
#include <string_view>

namespace qos::posix::hosts_file {

struct Line {
	address_text::Ipv4 address;
	std::string_view name;		// the first, canonical one; points into the line
	std::string_view aliases;	// the other names, as written
};

// The first line of rest (without its '\n' or "\r\n"); rest keeps what follows
std::string_view next_line(std::string_view &rest);

// One line: its IPv4 address and names, nothing for a blank or comment line,
// an IPv6 address, or one without a name
[[nodiscard]] std::optional<Line> read_line(std::string_view line);

// Whether name is the line's name or one of its aliases
[[nodiscard]] bool has_name(const Line &line, std::string_view name);

} // namespace qos::posix::hosts_file
