#pragma once

// The interface of the ring 0 module nvme (Src/modules/nvme/): NVMe disks
// (Docs/Nvme.md), so far only read. It gives them to the module ata
// (ata::add_disk), through which everyone uses them. Plain C++: it needs
// nothing from QOS.

#include <cstdint>

namespace nvme {

// nvme::count() -> how many disks it gave to ata
std::uint32_t count();

} // namespace nvme
