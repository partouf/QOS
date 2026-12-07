#pragma once

// The network settings file (etc/network.conf): one address per line (a
// device with several addresses has several lines; its gateway may be on
// any of them),
//
//   # driver device address/prefix [gateway address]
//   e1000 0 10.0.2.15/24 gateway 10.0.2.2
//
// words separated by spaces or tabs; a '#' starts a comment to the end of
// the line; blank lines are fine. This file only reads the text; applying
// it is the module's.
//
//   for (std::string_view rest = text; !rest.empty();) {
//       const auto line = netstack::settings_file::next_line(rest);
//       const auto entry = netstack::settings_file::read_line(line);
//       if (!entry) { ... entry.error() ... } else if (*entry) { ... **entry ... }
//   }

#include "ipv4.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

namespace netstack::settings_file {

constexpr std::uint32_t MAX_DRIVER_NAME = 15;	// a module name's limit

struct Entry {
	std::string_view driver;	// points into the line
	std::uint32_t device = 0;
	ipv4::Address address;
	std::uint8_t prefix_length = 0;
	ipv4::Address gateway;		// ipv4::ANY if the line has none
};

enum class Error : std::uint8_t {
	MISSING_WORDS,		// fewer than driver, device, address/prefix
	BAD_DRIVER,		// longer than a module name
	BAD_DEVICE,		// not a number
	BAD_ADDRESS,		// not a.b.c.d/prefix
	BAD_PREFIX,		// not 0-32
	BAD_GATEWAY,		// "gateway" without an address after it, or not a.b.c.d
	UNEXPECTED_WORD,	// anything else after the address
};

// The first line of rest (without its '\n' or "\r\n"); rest keeps what follows
std::string_view next_line(std::string_view &rest);

// The next word of rest, after spaces and tabs (rest keeps what follows);
// empty at the end
std::string_view next_word(std::string_view &rest);

// One line: an entry, nothing (a blank line or only a comment), or what is
// wrong with it
[[nodiscard]] std::expected<std::optional<Entry>, Error> read_line(std::string_view line);

} // namespace netstack::settings_file
