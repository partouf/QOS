#pragma once
// A device's message-signalled interrupts (MSI, msi.cpp): its MSI
// capability found in its capability list and set to send one message,
// its legacy (INTx) interrupt switched off.

#include "qos/modules/pci.h"

#include <cstdint>

namespace pci::msi {

// false if the device has no MSI capability
bool enable(const Device &device, std::uint64_t address, std::uint32_t data);

} // namespace pci::msi
