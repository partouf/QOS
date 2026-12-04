#pragma once

// The interface of the module startup (Src/modules/startup/): what QKernel
// runs once every module is installed. Plain C++: it needs nothing from
// QOS. Changing the boot sequence means changing that module (rebuild it,
// or put a new mods/startup on the image with qosfs); QKernel stays as it
// is.

#include <cstdint>

namespace startup {

// startup::run() -> runs the boot sequence; 0 (the programs' exit codes
// are printed by QKernel). QKernel calls it after install_modules, if a
// module exports it. Modules only.
std::uint32_t run();

} // namespace startup
