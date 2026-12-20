#pragma once

// The interfaces' settings from the settings file, etc/network.conf (its
// format: settings_file.h), read once when the module starts: each entry
// adds an address (and maybe the gateway) to its device's interface, and
// the boot shows one line per entry (or what is wrong with a line). No
// file: no interfaces.

#include "link/interface.h"
#include "tcp/tcp_settings.h"

#include <string_view>

namespace netstack::configuration {

constexpr std::string_view PATH = "etc/network.conf";

void apply_settings_file(Interfaces &interfaces);

// TCP's settings from etc/tcp.conf (tcp_settings.h): the boot shows one
// line per problem and one with what differs from the defaults. No file:
// the defaults.
constexpr std::string_view TCP_PATH = "etc/tcp.conf";

[[nodiscard]] tcp::TcpSettings read_tcp_settings();

} // namespace netstack::configuration
