#pragma once
// Changing the module ata's partition tables and writing new volumes into
// partitions, for programs (the exports ata::create_table, add_partition,
// ..., write_volume, finish_volume; Docs/Partitions.md): the table loaded
// through the cache, changed by partition_editor.h, checked against what
// fs claimed (claims.h), written, flushed and read again, all under the
// disk's own lock for changes, so two programs' changes don't mix.
#include "partition_editor.h"

#include "qos/modules/ata.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace ata::table_changes {

Change create(Disk disk, Scheme scheme);
// partition's unique GUID is made here
Change add(Disk disk, qos::storage::partition_editor::NewPartition partition);
Change remove(Disk disk, std::uint32_t number);
Change set_type(Disk disk, std::uint32_t number, const qos::storage::partition_editor::PartitionType &type);
Change set_active(Disk disk, std::uint32_t number, bool is_active);

Change write_volume(Disk disk, std::uint32_t number, std::uint64_t lba, std::uint32_t count,
	std::span<const std::byte> data);
Change finish_volume(Disk disk, std::uint32_t number);

} // namespace ata::table_changes
