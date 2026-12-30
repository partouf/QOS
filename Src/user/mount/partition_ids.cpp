#include "partition_ids.h"

#include "qos/guid.h"
#include "qos/runtime/format.h"

#include <cstdint>

#include <string_view>

namespace partition_ids::detail {

bool is_only_disk_with(const std::uint32_t signature)
{
	std::uint32_t disks = 0;
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		ata::Table table;
		if (ata::table(static_cast<ata::Disk>(number), table) && table.scheme == ata::Scheme::MBR
			&& table.disk_signature == signature) {
			++disks;
		}
	}
	return disks == 1;
}

} // namespace partition_ids::detail

namespace partition_ids {

std::string id_of(const ata::Disk disk, const ata::Table &table, const ata::Partition &partition)
{
	if (table.scheme == ata::Scheme::GPT) {
		char guid[36];
		qos::format_guid(partition.unique_guid, guid);
		return "guid " + std::string{guid, sizeof(guid)};
	}
	if (table.disk_signature != 0 && detail::is_only_disk_with(table.disk_signature)) {
		return fmt::format("mbr 0x{:08X} {}", table.disk_signature, partition.number);
	}
	return fmt::format("disk {} partition {}", static_cast<std::uint32_t>(disk), partition.number);
}

} // namespace partition_ids
