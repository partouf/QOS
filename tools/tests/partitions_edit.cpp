// partitions_edit IMAGE COMMAND ARGS...: the module ata's partition table
// editor (Src/modules/ata/partition_editor.h) on a disk image, for
// tools/tests/partitions.sh, which checks the result with sfdisk and
// sgdisk. Commands:
//   new mbr|gpt
//   add FIRST SECTORS TYPE [NAME] [active]   TYPE: hex (MBR) or a GUID (GPT)
//   remove N
//   type N TYPE
//   active N
// FIRST and SECTORS are 512-byte sectors; BLOCK_BYTES=4096 in the
// environment: a disk with such blocks. Exits with 0, or 1 and the editor's result.
#include "partition_editor.h"
#include "partition_table.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <string_view>

namespace {

namespace partition_table = qos::storage::partition_table;
namespace partition_editor = qos::storage::partition_editor;

class FileDisk final : public partition_table::SectorReader {
public:
	FileDisk(std::FILE *file, const std::uint32_t block_sectors) : file_{file}, block_sectors_{block_sectors}
	{
		std::fseek(file, 0, SEEK_END);
		sectors_ = static_cast<std::uint64_t>(std::ftell(file)) / partition_table::SECTOR_SIZE;
	}
	std::uint64_t sectors() const override { return sectors_; }
	std::uint32_t block_sectors() const override { return block_sectors_; }
	bool read(const std::uint64_t lba, std::uint8_t *sector) override
	{
		return lba < sectors_ && std::fseek(file_, static_cast<long>(lba * partition_table::SECTOR_SIZE), SEEK_SET) == 0
			&& std::fread(sector, partition_table::SECTOR_SIZE, 1, file_) == 1;
	}
	bool write(const partition_editor::Run &run)
	{
		return std::fseek(file_, static_cast<long>(run.first_sector * partition_table::SECTOR_SIZE), SEEK_SET) == 0
			&& std::fwrite(run.bytes.data(), run.bytes.size(), 1, file_) == 1;
	}

private:
	std::FILE *file_;
	std::uint32_t block_sectors_;
	std::uint64_t sectors_ = 0;
};

void random_guid(std::uint8_t (&guid)[16])
{
	std::random_device source;
	for (auto &byte : guid) {
		byte = static_cast<std::uint8_t>(source());
	}
	partition_editor::mark_random_guid(guid);
}

// "0FC63DAF-8483-4772-8E79-3D69D8477DE4" into GPT's byte order
bool parse_guid(const std::string_view text, std::uint8_t (&guid)[16])
{
	if (text.size() != 36) {
		return false;
	}
	constexpr int ORDER[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	std::string hex;
	for (const char c : text) {
		if (c != '-') {
			hex += c;
		}
	}
	for (int i = 0; i < 16; ++i) {
		guid[ORDER[i]] = static_cast<std::uint8_t>(std::strtoul(hex.substr(2 * i, 2).c_str(), nullptr, 16));
	}
	return true;
}

partition_editor::PartitionType parse_type(const std::string_view text)
{
	partition_editor::PartitionType type{};
	if (!parse_guid(text, type.guid)) {
		type.mbr_type = static_cast<std::uint8_t>(std::strtoul(std::string{text}.c_str(), nullptr, 16));
	}
	return type;
}

} // namespace

int main(const int argc, char **argv)
{
	if (argc < 3) {
		std::fprintf(stderr, "usage: partitions_edit IMAGE COMMAND ARGS...\n");
		return 2;
	}
	std::FILE *file = std::fopen(argv[1], "r+b");
	if (file == nullptr) {
		return 2;
	}
	const char *const block_bytes = std::getenv("BLOCK_BYTES");
	FileDisk disk{file, block_bytes != nullptr ? static_cast<std::uint32_t>(std::atoi(block_bytes)) / partition_table::SECTOR_SIZE : 1};
	partition_editor::Editor editor;
	auto result = editor.load(disk);
	const std::string_view command = argv[2];
	const auto number = argc > 3 ? static_cast<std::uint32_t>(std::strtoul(argv[3], nullptr, 0)) : 0u;
	if (result != partition_editor::Result::DONE) {
	} else if (command == "new" && argc > 3 && std::string_view{argv[3]} == "gpt") {
		std::uint8_t guid[16];
		random_guid(guid);
		result = editor.create_gpt(guid);
	} else if (command == "new") {
		std::uint8_t signature[16];
		random_guid(signature);
		std::uint32_t value = 0;
		std::memcpy(&value, signature, sizeof(value));
		result = editor.create_mbr(value);
	} else if (command == "add" && argc > 5) {
		partition_editor::NewPartition partition{};
		partition.first_sector = std::strtoull(argv[3], nullptr, 0);
		partition.sectors = std::strtoull(argv[4], nullptr, 0);
		const auto type = parse_type(argv[5]);
		std::memcpy(partition.type_guid, type.guid, 16);
		partition.mbr_type = type.mbr_type;
		random_guid(partition.unique_guid);
		partition.name = argc > 6 ? argv[6] : "";
		partition.is_active = argc > 7 && std::string_view{argv[7]} == "active";
		std::uint32_t added = 0;
		result = editor.add(partition, added);
	} else if (command == "remove") {
		result = editor.remove(number);
	} else if (command == "type" && argc > 4) {
		result = editor.set_type(number, parse_type(argv[4]));
	} else if (command == "active") {
		result = editor.set_active(number, true);
	} else {
		std::fprintf(stderr, "partitions_edit: unknown command %s\n", argv[2]);
		return 2;
	}
	if (result != partition_editor::Result::DONE) {
		std::fprintf(stderr, "partitions_edit: %s: result %d\n", argv[2], static_cast<int>(result));
		return 1;
	}
	for (const auto &run : editor.runs()) {
		if (!disk.write(run)) {
			return 2;
		}
	}
	std::fclose(file);
	return 0;
}
