// The partitions of the module ata's disks (see partition_map.h)
#include "partition_map.h"
#include "qos/guid.h"
#include "qos/memory.h"
#include "qos/modules/debug.h"
#include "qos/text_line.h"

#include <string_view>

namespace qos::storage::partition_map::detail {

// A disk's sectors through the block cache, for the table reader
class CacheReader final : public partition_table::SectorReader {
public:
	CacheReader(Drive &drive, BlockCache &cache) : drive_{drive}, cache_{cache} {}

	std::uint64_t sectors() const override { return drive_.sectors(); }
	bool read(const std::uint64_t lba, std::uint8_t *sector) override { return cache_.read(drive_, lba, 1, sector); }
	std::uint32_t block_sectors() const override { return drive_.block_sectors(); }

private:
	Drive &drive_;
	BlockCache &cache_;
};

std::string_view scheme_name(const partition_table::Scheme scheme)
{
	switch (scheme) {
	case partition_table::Scheme::MBR:
		return "MBR";
	case partition_table::Scheme::GPT:
		return "GPT";
	case partition_table::Scheme::NONE:
		break;
	}
	return "no partition table";
}

// "ata: disk 4: GPT, 4 partitions" and what was unusual about the table
void log_table(const std::uint32_t disk, const partition_table::Table &table)
{
	TextLine line;
	line.add("ata: disk ").add_number(disk).add(": ").add(scheme_name(table.scheme));
	if (table.scheme != partition_table::Scheme::NONE) {
		line.add(", ").add_number(table.count).add(table.count == 1 ? " partition" : " partitions");
	}
	constexpr struct {
		std::uint32_t flag;
		std::string_view text;
	} FLAGS[] = {
		{partition_table::GPT_FROM_BACKUP, ", the primary GPT is bad: from the backup"},
		{partition_table::GPT_BACKUP_BAD, ", the backup GPT is bad"},
		{partition_table::GPT_INVALID, ", a protective MBR without a valid GPT"},
		{partition_table::HYBRID_MBR, ", a hybrid MBR"},
		{partition_table::ENTRIES_SKIPPED, ", entries skipped"},
		{partition_table::EBR_CHAIN_BROKEN, ", the logical partitions' chain is broken"},
		{partition_table::TRUNCATED, ", more than 128 partitions"},
	};
	for (const auto &flag : FLAGS) {
		if ((table.flags & flag.flag) != 0) {
			line.add(flag.text);
		}
	}
	debug::log(line.add("\n").view());
}

// "ata: disk 4 partition 1: sectors 2048+16384, EFI system, type C12A7328-..."
// or "... type 0x0C, active"
void log_partition(const std::uint32_t disk, const partition_table::Partition &partition, const bool is_gpt)
{
	TextLine line;
	line.add("ata: disk ").add_number(disk).add(" partition ").add_number(partition.number).add(": sectors ");
	line.add_number(partition.first_sector).add("+").add_number(partition.sectors);
	if (is_gpt) {
		char guid[36];
		qos::format_guid(partition.type_guid, guid);
		line.add(", \"").add(std::string_view{partition.name, partition.name_length}).add("\", type ");
		line.add(std::string_view{guid, sizeof(guid)});
	} else {
		line.add(", type ").add_hex(partition.mbr_type);
		line.add((partition.flags & partition_table::ACTIVE) != 0 ? ", active" : "");
		line.add((partition.flags & partition_table::LOGICAL) != 0 ? ", logical" : "");
	}
	debug::log(line.add("\n").view());
}

} // namespace qos::storage::partition_map::detail

namespace qos::storage {

void PartitionMap::read(const std::uint32_t disk, Drive &drive, BlockCache &cache)
{
	namespace detail = partition_map::detail;
	if (disk >= ata::DISKS) {
		return;
	}
	auto *found = new partition_table::Partition[partition_table::MAX_PARTITIONS];
	detail::CacheReader reader{drive, cache};
	const auto table = partition_table::read(reader, std::span{found, partition_table::MAX_PARTITIONS});

	auto *kept = new Disk{table, table.count != 0 ? new partition_table::Partition[table.count] : nullptr};
	for (std::uint32_t i = 0; i < table.count; ++i) {
		kept->partitions[i] = found[i];
	}
	delete[] found;

	detail::log_table(disk, table);
	for (std::uint32_t i = 0; i < table.count; ++i) {
		detail::log_partition(disk, kept->partitions[i], table.scheme == partition_table::Scheme::GPT);
	}
	Disk *replaced = nullptr;
	{
		const SpinLock::Hold hold{lock_};
		replaced = disks_[disk];
		disks_[disk] = kept;
	}
	if (replaced != nullptr) {
		delete[] replaced->partitions;
		delete replaced;
	}
}

bool PartitionMap::table(const std::uint32_t disk, partition_table::Table &table) const
{
	const SpinLock::Hold hold{lock_};
	if (disk >= ata::DISKS || disks_[disk] == nullptr) {
		return false;
	}
	table = disks_[disk]->table;
	return true;
}

bool PartitionMap::partition(const std::uint32_t disk, const std::uint32_t index,
	partition_table::Partition &partition) const
{
	const SpinLock::Hold hold{lock_};
	if (disk >= ata::DISKS || disks_[disk] == nullptr || index >= disks_[disk]->table.count) {
		return false;
	}
	partition = disks_[disk]->partitions[index];
	return true;
}

bool PartitionMap::numbered(const std::uint32_t disk, const std::uint32_t number,
	partition_table::Partition &partition) const
{
	const SpinLock::Hold hold{lock_};
	if (disk >= ata::DISKS || disks_[disk] == nullptr) {
		return false;
	}
	for (std::uint32_t i = 0; i < disks_[disk]->table.count; ++i) {
		if (disks_[disk]->partitions[i].number == number) {
			partition = disks_[disk]->partitions[i];
			return true;
		}
	}
	return false;
}

} // namespace qos::storage
