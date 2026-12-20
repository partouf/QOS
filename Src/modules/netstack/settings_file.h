#pragma once

// The network settings file (etc/network.conf): one address per line (a
// device with several addresses has several lines; its gateway may be on
// any of them),
//
//   # driver device address/prefix [gateway address]
//   e1000 0 10.0.2.15/24 gateway 10.0.2.2
//
// This file only reads the text (qos/config_reader.h); applying it is the
// module's.

#include "ip/ipv4.h"
#include "qos/config_reader.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace netstack::settings_file {

constexpr std::uint32_t MAX_DRIVER_NAME = 15;	// a module name's limit

struct Entry {
	std::uint32_t line = 0;
	std::string_view driver;	// points into the text
	std::uint32_t device = 0;
	ipv4::Address address;
	std::uint8_t prefix_length = 0;
	ipv4::Address gateway;		// ipv4::ANY if the line has none
};

[[nodiscard]] std::vector<Entry> read_entries(qos::config::Reader &file);

} // namespace netstack::settings_file
