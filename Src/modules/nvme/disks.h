#pragma once
// Every NVMe controller's namespaces, given to the module ata as disks
#include <cstdint>

namespace nvme::disks {

void find();
std::uint32_t count();

} // namespace nvme::disks
