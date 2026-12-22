#pragma once
// The partitions of the module ata's disks: each disk's table read in
// init(), through the block cache (partition_table.h), and again after a
// program changed it (table_changes.h); kept for the exports ata::table
// and ata::partition, and logged on COM1 ("ata: disk 4: GPT, 4
// partitions", a line per partition). A table read again replaces the old
// one under the lock, which readers hold only while they copy theirs out.

#include "block_cache.h"
#include "drive.h"
#include "partition_table.h"
#include "qos/spinlock.h"
#include "qos/modules/ata.h"

#include <cstdint>

namespace qos::storage {

class PartitionMap {
public:
	// Read and keep disk's table (disk: its number, drive: the disk), in
	// place of the one kept before
	void read(std::uint32_t disk, Drive &drive, BlockCache &cache);

	// A copy of disk's table; false if it wasn't read (no disk with that number)
	bool table(std::uint32_t disk, partition_table::Table &table) const;
	// A copy of partition index of disk; false past the last
	bool partition(std::uint32_t disk, std::uint32_t index, partition_table::Partition &partition) const;
	// The same by its number (partition_table::Partition::number)
	bool numbered(std::uint32_t disk, std::uint32_t number, partition_table::Partition &partition) const;

private:
	struct Disk {
		partition_table::Table table;
		partition_table::Partition *partitions;	// table.count of them, on the heap
	};
	Disk *disks_[ata::DISKS] = {};	// nullptr: not read
	mutable SpinLock lock_;
};

} // namespace qos::storage
