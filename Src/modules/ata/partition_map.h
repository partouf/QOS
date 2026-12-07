#pragma once
// The partitions of the module ata's disks: each disk's table read once,
// in init(), through the block cache (partition_table.h), kept for the
// exports ata::table and ata::partition, and logged on COM1 ("ata: disk 4:
// GPT, 4 partitions", a line per partition). Read only after init(), so
// no lock.

#include "block_cache.h"
#include "drive.h"
#include "partition_table.h"
#include "qos/modules/ata.h"

#include <cstdint>

namespace qos::storage {

class PartitionMap {
public:
	// Read and keep disk's table (disk: its number, drive: the disk)
	void read(std::uint32_t disk, Drive &drive, BlockCache &cache);

	// disk's table; nullptr if it wasn't read (no disk with that number)
	const partition_table::Table *table(std::uint32_t disk) const;
	// Partition index of disk; nullptr past the last
	const partition_table::Partition *partition(std::uint32_t disk, std::uint32_t index) const;

private:
	struct Disk {
		partition_table::Table table;
		partition_table::Partition *partitions;	// table.count of them, on the heap
	};
	Disk *disks_[ata::DISKS] = {};	// nullptr: not read
};

} // namespace qos::storage
