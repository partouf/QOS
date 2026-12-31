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

// Every network driver, each kept in lib/ whether it is enabled
// (is_installed: also in mods/) or not: sbin/netmod
constexpr std::string_view NETWORK_DRIVERS = "lib/net-";
std::vector<Module> network_drivers();
bool is_network_driver(std::string_view name);

} // namespace hardware
