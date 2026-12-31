// partitions_dump IMAGE [SECTORS [BLOCK]]: the module ata's partition table reader
// (Src/modules/ata/partition_table.h) on a disk image, printed as JSON for
// tools/tests/partitions.sh, which compares it with sfdisk -J. SECTORS: the
// disk's size when IMAGE holds only its first sectors (a dump of a real
// disk's tables); the sectors past the file can't be read; 0: the file's. BLOCK: the disk's
// block size in bytes (512).
#include "partition_table.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

namespace partition_table = qos::storage::partition_table;

class FileReader final : public partition_table::SectorReader {
public:
	FileReader(std::FILE *file, const std::uint64_t disk_sectors, const std::uint32_t block_bytes)
		: block_sectors_{block_bytes / partition_table::SECTOR_SIZE}
	{
		std::fseek(file, 0, SEEK_END);
		file_sectors_ = static_cast<std::uint64_t>(std::ftell(file)) / partition_table::SECTOR_SIZE;
		sectors_ = disk_sectors > file_sectors_ ? disk_sectors : file_sectors_;
		file_ = file;
	}
	std::uint64_t sectors() const override { return sectors_; }
	std::uint32_t block_sectors() const override { return block_sectors_; }
	bool read(const std::uint64_t lba, std::uint8_t *sector) override
	{
		return lba < file_sectors_
			&& std::fseek(file_, static_cast<long>(lba) * partition_table::SECTOR_SIZE, SEEK_SET) == 0
			&& std::fread(sector, partition_table::SECTOR_SIZE, 1, file_) == 1;
	}

private:
	std::FILE *file_ = nullptr;
	std::uint64_t file_sectors_ = 0;
	std::uint64_t sectors_ = 0;
	std::uint32_t block_sectors_;
};

// A GUID as text, from its mixed-endian bytes on disk
std::string guid_text(const std::uint8_t *bytes)
{
	char text[37];
	std::snprintf(text, sizeof(text), "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", bytes[3],
		bytes[2], bytes[1], bytes[0], bytes[5], bytes[4], bytes[7], bytes[6], bytes[8], bytes[9], bytes[10], bytes[11],
		bytes[12], bytes[13], bytes[14], bytes[15]);
	return text;
}

const char *scheme_name(const partition_table::Scheme scheme)
{
	switch (scheme) {
	case partition_table::Scheme::MBR:
		return "dos";
	case partition_table::Scheme::GPT:
		return "gpt";
	case partition_table::Scheme::NONE:
		break;
	}
	return "none";
}

} // namespace

int main(const int argc, char **argv)
{
	if (argc < 2 || argc > 4) {
		std::fprintf(stderr, "usage: partitions_dump IMAGE [SECTORS [BLOCK]]\n");
		return 2;
	}
	std::FILE *file = std::fopen(argv[1], "rb");
	if (file == nullptr) {
		std::perror(argv[1]);
		return 2;
	}
	FileReader reader{file, argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 0,
		argc > 3 ? static_cast<std::uint32_t>(std::strtoul(argv[3], nullptr, 0)) : partition_table::SECTOR_SIZE};
	std::vector<partition_table::Partition> found(partition_table::MAX_PARTITIONS);
	const auto table = partition_table::read(reader, found);
	std::printf("{\"label\": \"%s\", \"flags\": %u, \"partitions\": [", scheme_name(table.scheme), table.flags);
	for (std::uint32_t i = 0; i < table.count; ++i) {
		const auto &p = found[i];
		std::printf("%s{\"number\": %u, \"start\": %llu, \"size\": %llu, ", i == 0 ? "" : ", ", p.number,
			static_cast<unsigned long long>(p.first_sector), static_cast<unsigned long long>(p.sectors));
		if (table.scheme == partition_table::Scheme::GPT) {
			std::printf("\"type\": \"%s\", \"uuid\": \"%s\", \"name\": \"%.*s\"", guid_text(p.type_guid).c_str(),
				guid_text(p.unique_guid).c_str(), p.name_length, p.name);
		} else {
			std::printf("\"type\": \"%x\", \"active\": %s, \"logical\": %s", p.mbr_type,
				(p.flags & partition_table::ACTIVE) != 0 ? "true" : "false",
				(p.flags & partition_table::LOGICAL) != 0 ? "true" : "false");
		}
		std::printf("}");
	}
	std::printf("]}\n");
	std::fclose(file);
	return 0;
}
