#pragma once

// Config files for modules (Src/cpp/common/config_file.cpp, linked with
// config_reader.cpp by those that use it; they import fs and debug): loaded
// whole, and what is wrong with them on the screen. What is in them:
// qos/config_reader.h.

#include "qos/config_reader.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace qos::config {

// The whole text; nothing if there is no such file, or it can't be read
// (which is said)
std::optional<std::string> load(std::string_view path);

// A line each: "etc/display.conf line 14: vsync: 'of' is none of: on off"
void print_problems(std::string_view path, std::span<const Problem> problems);

} // namespace qos::config
