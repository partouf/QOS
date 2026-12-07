#pragma once

// The interface of the ring 0 module ata (Src/modules/ata/): ATA hard
// disks, on IDE (the legacy ports, PIO mode with polling:
// qos::storage::AtaDisk, qos/storage/ata_disk.h) or as SATA disks on AHCI
// controllers (DMA, polled). Plain C++: it needs nothing from QOS.
//
// Disks are numbered 0 to DISKS - 1: 0-3 are the IDE positions (primary
// master, primary slave, secondary master, secondary slave), 4 and up the
// AHCI disks in the order found (controllers as pci lists them, then port
// by port). A number without a disk has 0 sectors. The module looks for
// all of them when it loads.
//
// The module keeps a cache of sectors (32 of them): read() of one sector
// (a file system's tables) usually comes from memory, and write() is done
// in the sense that every later read() sees it, but it is only certainly
// on the medium after flush(). Writes reach the disk in the order they
// were made.
//
// read(), write() and flush() give raw access to every sector, so they are for
// modules and the kernel only (MODULES_ONLY): programs can't import them.
// The fs module reads files through them.

#include <cstdint>
#include <span>
#include <string_view>

namespace ata {

constexpr std::uint32_t DISKS = 16;
constexpr std::uint32_t FIRST_AHCI_DISK = 4;

// The module's event topic (qos/modules/events.h), for modules only: after
// every write, an event with key = the disk, data[0] = the first sector,
// data[1] = how many, kind SECTORS_WRITTEN. A MERGE topic: the same write
// twice in a row arrives once. Published once the data is in the cache
// (what readers see), not when it is on the medium. Find it with
// events::find_topic(ata::TOPIC).
constexpr std::string_view TOPIC = "ata.sectors";
constexpr std::uint32_t SECTORS_WRITTEN = 1;

// ata::sectors(disk) -> the disk's size in 512-byte sectors; 0 if there is
// no ATA disk at that position
std::uint32_t sectors(std::uint32_t disk);

// ata::model(disk, name) -> the length of the disk's model name, written
// into name (cut off if it is too small); 0 if there is no ATA disk
std::uint32_t model(std::uint32_t disk, std::span<char> name);

// ata::read(disk, lba, count, buffer) -> whether count sectors from sector
// lba were read into buffer (at least count * 512 bytes). Modules only.
bool read(std::uint32_t disk, std::uint32_t lba, std::uint32_t count, std::span<char> buffer);

// ata::write(disk, lba, count, data) -> whether count sectors from data (at
// least count * 512 bytes) were written from sector lba on: one sector into
// the cache (the disk gets it later), more straight to the disk. Sector 0
// (the boot sector) is refused. Modules only.
bool write(std::uint32_t disk, std::uint32_t lba, std::uint32_t count, std::span<const char> data);

// ata::flush(disk) -> whether everything written to the disk so far is on
// the medium: the cached sectors written back, in order, then the disk's
// own cache flushed. Modules only.
bool flush(std::uint32_t disk);

} // namespace ata
