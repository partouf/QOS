#pragma once

// What this machine has, and the modules in its mods/
#include "matching.h"
#include "module_file.h"

#include <string_view>
#include <vector>

namespace hardware {

constexpr std::string_view MODULES_DIRECTORY = "mods/";

Machine this_machine();

// Files that aren't modules are left out
std::vector<Module> modules_on_disk();
// Those, then the drivers this machine hasn't got
std::vector<Module> all_modules();

} // namespace hardware
