// Installing the modules at boot (module_installation.cpp)
#pragma once

#include "qos/abi/boot_info.h"
#include "qos/abi/module_api.h"

namespace qos::kernel::detail {

// First the modules stage 2 loaded (what it takes to read the disk), then
// every other file of mods/ on the disk marked a module (fs::MODULE: the
// QOS format's ATTR_MODULE, FAT's SYSTEM), through fs; each module's
// init() gets environment
void install_modules(const qos::BootInfo &boot_info, const qos::module_api::Environment &environment);

} // namespace qos::kernel::detail
