#pragma once
// The module ata's disks (disks.cpp): found once, by start(); every read
// and write goes through one cache of sectors (block_cache.h), every write
// is published on the topic ata::TOPIC, and each disk's partition table is
// read in start() (partition_map.h), and again after a change
// (table_changes.h: read_table_again). Sector numbers are 64 bits
// here (a partition past 2^32 sectors: the drive refuses what it can't
// reach).
#include "partition_table.h"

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

// Another module's disk at the next free number; false if there is none
bool add(const AddedDisk &disk);

std::uint64_t sectors(Disk disk);	// 0: no such disk
std::uint32_t block_sectors(Disk disk);	// ata::block_sectors
std::string_view model(Disk disk);	// "" if there is none
bool read(Disk disk, std::uint64_t lba, std::uint32_t count, std::span<std::byte> buffer);
// Never the boot sector
bool write(Disk disk, std::uint64_t lba, std::uint32_t count, std::span<const std::byte> data);
bool write_boot(Disk disk, std::span<const std::byte> data);
bool flush(Disk disk);
bool flush_all();	// every disk that can be written; false if one failed
ata::CacheCounters cache_counters();	// the sector cache's, since boot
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
// Partition number (qos::storage::partition_table::Partition::number) of
// the disk's table as read; false if there is none
bool numbered_partition(Disk disk, std::uint32_t number, qos::storage::partition_table::Partition &partition);

// Whether the boot disk is in memory (memdisk): then the machine's disks
// are only read, unless allow_writes() lifted that for one
bool is_booted_from_memory();

// For changing tables and volumes (table_changes.h):
// whether there is such a disk and it may be written (the memdisk rule)
bool is_writable(Disk disk);
// As write(), sector 0 too: a table's sectors
bool write_table(Disk disk, std::uint64_t lba, std::uint32_t count, std::span<const std::uint8_t> data);
// The table read again after a change, ata::TABLE_CHANGED published
void read_table_again(Disk disk);
// ata::VOLUME_WRITTEN published for sectors first_sector.. of disk
void volume_written(Disk disk, std::uint64_t first_sector, std::uint64_t sectors);

} // namespace ata::disks
