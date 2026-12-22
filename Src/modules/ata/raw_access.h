#pragma once
// Raw sectors for an installer (ata::raw_read, raw_write, raw_flush): only
// while QOS runs from a disk in memory, only on a disk allow_writes()
// unlocked; everything goes through disks.h, so through the cache.
#include "qos/modules/ata.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace ata::raw_access {

RawResult read(Disk disk, std::uint64_t lba, std::span<std::byte> out);
// Sector 0, if it is among them, written last (disks::write_boot)
RawResult write(Disk disk, std::uint64_t lba, std::span<const std::byte> data);
RawResult flush(Disk disk);

} // namespace ata::raw_access
