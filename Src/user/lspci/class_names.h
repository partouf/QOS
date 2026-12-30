#pragma once

// What a PCI device is, by its class, subclass and programming interface:
// "Ethernet controller" (also for bin/hardware)
#include "qos/modules/pci.h"

#include <string_view>

namespace lspci {

std::string_view name_of(const pci::Device &device);

} // namespace lspci
