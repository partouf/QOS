#pragma once
// The module ata's disks (disks.cpp): found once, by start(); every read
// and write goes through one cache of sectors (block_cache.h), every write
// is published on the topic ata::TOPIC, and each disk's partition table is
// read once, in start() (partition_map.h). Sector numbers are 64 bits
// here (a partition past 2^32 sectors: the drive refuses what it can't
// reach).
#include "qos/modules/ata.h"
#include "qos/abi/module_api.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace ata::disks {

// Finds the disks (only read while the boot disk is in memory); false if
// the topic couldn't be made
bool start(const qos::module_api::Environment &environment);

std::uint64_t sectors(Disk disk);	// 0: no such disk
std::string_view model(Disk disk);	// "" if there is none
bool read(Disk disk, std::uint64_t lba, std::uint32_t count, std::span<std::byte> buffer);
// Never the boot sector
bool write(Disk disk, std::uint64_t lba, std::uint32_t count, std::span<const std::byte> data);
bool write_boot(Disk disk, std::span<const std::byte> data);
bool flush(Disk disk);
// The memdisk rule lifted for disk, until restart (program: who asked, for
// the line it prints); false if there is no such disk
bool allow_writes(Disk disk, std::uint32_t program);
std::uint32_t report(Disk disk, ata::Report kind, std::span<std::uint8_t, ata::REPORT_SIZE> out);

// The disk's partition table, and partition index of it, as the
// interface has them; false if there is none
bool table(Disk disk, Table &table);
bool partition(Disk disk, std::uint32_t index, Partition &partition);
// Sectors lba.. of partition index, if they lie within it
bool read_partition(Disk disk, std::uint32_t index, std::uint64_t lba, std::uint32_t count, std::span<std::byte> buffer);
bool write_partition(Disk disk, std::uint32_t index, std::uint64_t lba, std::uint32_t count,
	std::span<const std::byte> data);

} // namespace ata::disks
