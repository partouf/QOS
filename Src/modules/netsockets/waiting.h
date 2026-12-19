#pragma once

// Waiting for several of the caller's sockets, streams and listeners at
// once (the export wait): netstack's wait on what is behind them

#include "qos/modules/netsockets.h"

#include <cstdint>
#include <span>

namespace netsockets::waiting {

// Each thing's ready set; how many have any, 0 if timeout_ms passed first
std::uint32_t wait(std::span<::sockets::WaitFor> things, std::uint32_t timeout_ms);

} // namespace netsockets::waiting
