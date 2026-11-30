#pragma once

// The interface of the ring 0 module ata (Src/modules/ata/): ATA (IDE)
// hard disks through the legacy ports, PIO mode with polling (qos::AtaDisk,
// qos/ata_disk.h). Plain C++: it needs nothing from QOS.
//
// Disks are numbered 0-3: primary master, primary slave, secondary
// master, secondary slave. The module probes all four when it loads.
//
// read() gives raw access to every sector, so it is for modules and the
// kernel only (MODULES_ONLY): programs can't import it. The fs module
// reads files through it.

#include <cstdint>
#include <span>

namespace ata {

// ata::sectors(disk) -> the disk's size in 512-byte sectors; 0 if there is
// no ATA disk at that position
std::uint32_t sectors(std::uint32_t disk);

// ata::model(disk, name) -> the length of the disk's model name, written
// into name (cut off if it is too small); 0 if there is no ATA disk
std::uint32_t model(std::uint32_t disk, std::span<char> name);

// ata::read(disk, lba, count, buffer) -> whether count sectors from sector
// lba were read into buffer (at least count * 512 bytes). Modules only.
bool read(std::uint32_t disk, std::uint32_t lba, std::uint32_t count, std::span<char> buffer);

} // namespace ata
