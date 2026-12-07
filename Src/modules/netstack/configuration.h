#pragma once

// The interfaces' settings from the settings file, etc/network.conf (its
// format: settings_file.h), read once when the module starts: each entry
// configures an interface, and the boot shows one line per entry (or what
// is wrong with a line). No file: no interfaces.

#include "interface.h"

#include <string_view>

namespace netstack::configuration {

constexpr std::string_view PATH = "etc/network.conf";

void apply_settings_file(Interfaces &interfaces);

} // namespace netstack::configuration
