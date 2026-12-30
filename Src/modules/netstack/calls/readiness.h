#pragma once

// Waiting for several bindings, connections and listeners at once (the
// export wait: netsockets' wait, a program's poll), through waiters.h

#include "qos/modules/netstack.h"

#include <cstdint>
#include <span>

namespace netstack::readiness {

// Each thing's ready set; how many have any, 0 if timeout_ms passed first
std::uint32_t wait(std::span<sockets::WaitFor> things, std::uint32_t timeout_ms);

// netstack::watch; waiters::forget takes it back
std::uint32_t watch(std::span<sockets::WaitFor> things);

} // namespace netstack::readiness
