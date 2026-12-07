#pragma once
// The AHCI controllers on PCI (class 01, subclass 06, interface 01): found
// through the module pci, switched to AHCI mode with their interrupts off,
// and a started AhciPort for every port with a disk.

#include "ahci_port.h"

#include <cstdint>

namespace qos::storage::ahci {

// Up to room started ports with a disk into ports, controller by
// controller, port by port; how many. Logs each controller and disk on
// COM1.
std::uint32_t find_disks(AhciPort **ports, std::uint32_t room);

} // namespace qos::storage::ahci
