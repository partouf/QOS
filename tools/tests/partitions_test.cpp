// Host test of the partition table reader (Src/modules/ata/partition_table.h;
// tools/tests/run.sh): tables built in memory for what partitioning tools
// won't make (loops, overlaps, damage). Real tables from sfdisk and sgdisk:
// tools/tests/partitions.sh.
#include "crc32.h"
#include "partition_table.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace partition_table = qos::storage::partition_table;
namespace crc32 = qos::storage::crc32;

int checks = 0;
int failed = 0;

void check(const bool ok, const std::string &what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what.c_str());
	}
}

constexpr std::uint32_t SECTOR = partition_table::SECTOR_SIZE;

// A disk in memory
class Disk final : public partition_table::SectorReader {
public:
	explicit Disk(const std::uint32_t sectors) : bytes_(std::size_t{sectors} * SECTOR) {}

	std::uint64_t sectors() const override { return bytes_.size() / SECTOR; }
	bool read(const std::uint64_t lba, std::uint8_t *sector) override
	{
		if (lba >= sectors()) {
			return false;
		}
		std::memcpy(sector, sector_at(static_cast<std::uint32_t>(lba)), SECTOR);
		return true;
	}

	std::uint8_t *sector_at(const std::uint32_t lba) { return bytes_.data() + std::size_t{lba} * SECTOR; }
	void put_16(const std::uint32_t lba, const std::uint32_t offset, const std::uint16_t value)
	{
		sector_at(lba)[offset] = static_cast<std::uint8_t>(value);
		sector_at(lba)[offset + 1] = static_cast<std::uint8_t>(value >> 8);
	}
	void put_32(const std::uint32_t lba, const std::uint32_t offset, const std::uint32_t value)
	{
		put_16(lba, offset, static_cast<std::uint16_t>(value));
		put_16(lba, offset + 2, static_cast<std::uint16_t>(value >> 16));
	}
	void put_64(const std::uint32_t lba, const std::uint32_t offset, const std::uint64_t value)
	{
		put_32(lba, offset, static_cast<std::uint32_t>(value));
		put_32(lba, offset + 4, static_cast<std::uint32_t>(value >> 32));
	}
	void sign(const std::uint32_t lba)
	{
		sector_at(lba)[510] = 0x55;
		sector_at(lba)[511] = 0xAA;
	}
	// MBR or EBR entry index (0-3) of sector lba
	void entry(const std::uint32_t lba, const std::uint32_t index, const std::uint8_t status, const std::uint8_t type,
		const std::uint32_t first, const std::uint32_t count)
	{
		const auto at = 0x1BE + 16 * index;
		sector_at(lba)[at] = status;
		sector_at(lba)[at + 4] = type;
		put_32(lba, at + 8, first);
		put_32(lba, at + 12, count);
		sign(lba);
	}

private:
	std::vector<std::uint8_t> bytes_;
};

struct Result {
	partition_table::Table table;
	std::vector<partition_table::Partition> found;
};

Result read(Disk &disk, const std::uint32_t room = partition_table::MAX_PARTITIONS)
{
	Result result{{}, std::vector<partition_table::Partition>(room)};
	result.table = partition_table::read(disk, result.found);
	result.found.resize(result.table.count);
	return result;
}

// One GPT entry (index) of the array at array_lba: type 1 byte (the rest of
// its GUID zero), first..last inclusive, name in ASCII
void gpt_entry(Disk &disk, const std::uint32_t array_lba, const std::uint32_t index, const std::uint8_t type,
	const std::uint64_t first, const std::uint64_t last, const std::u16string_view name = u"")
{
	const auto lba = array_lba + index * 128 / SECTOR;
	const auto offset = index * 128 % SECTOR;
	disk.sector_at(lba)[offset] = type;
	disk.sector_at(lba)[offset + 0x10] = static_cast<std::uint8_t>(index + 1);	// unique GUID
	disk.put_64(lba, offset + 0x20, first);
	disk.put_64(lba, offset + 0x28, last);
	for (std::size_t i = 0; i < name.size(); ++i) {
		disk.put_16(lba, offset + 0x38 + 2 * static_cast<std::uint32_t>(i), name[i]);
	}
}

// A GPT header at lba for an array of 128 entries at array_lba (already
// filled), with both CRCs
void gpt_header(Disk &disk, const std::uint32_t lba, const std::uint32_t alternate, const std::uint32_t array_lba)
{
	constexpr std::uint32_t ENTRIES = 128;
	std::memcpy(disk.sector_at(lba), "EFI PART", 8);
	disk.put_32(lba, 0x08, 0x00010000);
	disk.put_32(lba, 0x0C, 92);
	disk.put_64(lba, 0x18, lba);
	disk.put_64(lba, 0x20, alternate);
	disk.put_64(lba, 0x28, 34);
	disk.put_64(lba, 0x30, disk.sectors() - 34);	// 33 for the backup array, 1 for its header
	disk.put_64(lba, 0x48, array_lba);
	disk.put_32(lba, 0x50, ENTRIES);
	disk.put_32(lba, 0x54, 128);
	disk.put_32(lba, 0x58, crc32::finish(crc32::update(crc32::START, disk.sector_at(array_lba), ENTRIES * 128)));
	disk.put_32(lba, 0x10, 0);
	disk.put_32(lba, 0x10, crc32::finish(crc32::update(crc32::START, disk.sector_at(lba), 92)));
}

// A GPT disk: protective MBR, primary and backup, entries put by fill
template <typename Fill>
void make_gpt(Disk &disk, Fill fill)
{
	const auto last = static_cast<std::uint32_t>(disk.sectors() - 1);
	disk.entry(0, 0, 0, 0xEE, 1, last);
	fill(2);
	fill(last - 32);
	gpt_header(disk, last, 1, last - 32);
	gpt_header(disk, 1, last, 2);
}

void test_crc32()
{
	const std::string_view text = "123456789";
	const auto *bytes = reinterpret_cast<const std::uint8_t *>(text.data());
	check(crc32::finish(crc32::update(crc32::START, bytes, text.size())) == 0xCBF43926, "crc32: the check value");
	const auto in_parts = crc32::update(crc32::update(crc32::START, bytes, 4), bytes + 4, 5);
	check(crc32::finish(in_parts) == 0xCBF43926, "crc32: in two parts");
}

void test_mbr()
{
	{
		Disk disk{1000};
		disk.entry(0, 0, 0x80, 0x83, 10, 100);
		disk.entry(0, 1, 0x00, 0x83, 50, 100);	// overlaps the first
		disk.entry(0, 2, 0x00, 0x0C, 900, 200);	// past the end
		disk.entry(0, 3, 0x00, 0x07, 300, 50);
		const auto result = read(disk);
		check(result.table.scheme == partition_table::Scheme::MBR && result.found.size() == 2
				&& result.found[0].number == 1 && (result.found[0].flags & partition_table::ACTIVE) != 0
				&& result.found[1].number == 4 && result.found[1].mbr_type == 0x07,
			"mbr: overlapping and too long entries skipped");
		check(result.table.flags == partition_table::ENTRIES_SKIPPED, "mbr: ENTRIES_SKIPPED");
	}
	{
		Disk disk{1000};
		disk.entry(0, 0, 0x01, 0x83, 10, 100);	// status neither 0 nor 0x80
		check(read(disk).table.scheme == partition_table::Scheme::NONE, "mbr: an invalid status is no table");
	}
	{
		Disk disk{1000};
		disk.entry(0, 0, 0, 0x83, 10, 100);
		auto *sector = disk.sector_at(0);
		sector[0] = 0xEB;
		sector[2] = 0x90;
		std::memcpy(sector + 3, "NTFS    ", 8);
		check(read(disk).table.scheme == partition_table::Scheme::NONE, "mbr: NTFS from sector 0 is no table");
	}
	{
		Disk disk{1000};
		disk.entry(0, 0, 0, 0x83, 0, 100);	// starts at sector 0, the MBR itself
		const auto result = read(disk);
		check(result.table.scheme == partition_table::Scheme::MBR && result.found.empty()
				&& result.table.flags == partition_table::ENTRIES_SKIPPED,
			"mbr: a partition over the MBR skipped");
	}
}

void test_logical()
{
	{
		// An EBR whose next entry points back at itself
		Disk disk{1000};
		disk.entry(0, 0, 0, 0x0F, 100, 500);
		disk.entry(100, 0, 0, 0x83, 1, 50);
		disk.entry(100, 1, 0, 0x05, 0, 100);
		const auto result = read(disk);
		check(result.found.size() == 1 && result.found[0].number == 5 && result.found[0].first_sector == 101
				&& (result.found[0].flags & partition_table::LOGICAL) != 0,
			"logical: the one before the loop");
		check(result.table.flags == partition_table::EBR_CHAIN_BROKEN, "logical: a loop breaks the chain");
	}
	{
		// Three logical ones; the second EBR's partition leaves the extended one
		Disk disk{1000};
		disk.entry(0, 0, 0, 0x05, 100, 300);
		disk.entry(100, 0, 0, 0x83, 1, 50);
		disk.entry(100, 1, 0, 0x05, 100, 100);
		disk.entry(200, 0, 0, 0x83, 1, 500);
		disk.entry(200, 1, 0, 0x05, 150, 100);
		disk.entry(250, 0, 0, 0x82, 2, 40);
		const auto result = read(disk);
		check(result.found.size() == 2 && result.found[0].number == 5 && result.found[1].number == 7
				&& result.found[1].first_sector == 252 && result.found[1].mbr_type == 0x82,
			"logical: numbered in chain order, the one too long skipped");
		check(result.table.flags == partition_table::ENTRIES_SKIPPED, "logical: ENTRIES_SKIPPED");
	}
	{
		// The next EBR has no 55 AA
		Disk disk{1000};
		disk.entry(0, 0, 0, 0x05, 100, 300);
		disk.entry(100, 0, 0, 0x83, 1, 50);
		disk.entry(100, 1, 0, 0x05, 100, 100);
		const auto result = read(disk);
		check(result.found.size() == 1 && result.table.flags == partition_table::EBR_CHAIN_BROKEN,
			"logical: an EBR without 55 AA ends the chain");
	}
}

void test_gpt()
{
	{
		Disk disk{4096};
		make_gpt(disk, [&](const std::uint32_t array) {
			gpt_entry(disk, array, 0, 0xAA, 2048, 3071, u"first");
			gpt_entry(disk, array, 2, 0xBB, 20, 100);	// before FirstUsableLBA
			gpt_entry(disk, array, 3, 0xCC, 3000, 3100);	// overlaps the first
			gpt_entry(disk, array, 4, 0xDD, 3500, 3400);	// ends before it starts
			gpt_entry(disk, array, 5, 0xEE, 3200, 3299, u"näme é");
			gpt_entry(disk, array, 127, 0x11, 3300, 3399,
				u"exactly thirty-six characters long!!");
		});
		const auto result = read(disk);
		check(result.table.scheme == partition_table::Scheme::GPT && result.found.size() == 3,
			"gpt: three of six entries usable");
		check(result.table.flags == partition_table::ENTRIES_SKIPPED, "gpt: ENTRIES_SKIPPED");
		check(result.found.size() == 3 && result.found[0].number == 1 && result.found[0].sectors == 1024
				&& result.found[0].type_guid[0] == 0xAA && std::string_view{result.found[0].name, result.found[0].name_length} == "first",
			"gpt: the first entry");
		check(result.found.size() == 3 && std::string_view{result.found[1].name, result.found[1].name_length} == "n?me ?",
			"gpt: characters beyond ASCII as ?");
		check(result.found.size() == 3 && result.found[2].number == 128 && result.found[2].name_length == 36,
			"gpt: the last entry, a name without its zero");
	}
	{
		Disk disk{4096};
		make_gpt(disk, [&](const std::uint32_t array) {
			for (std::uint32_t i = 0; i < 5; ++i) {
				gpt_entry(disk, array, i, 0xAA, 100 + 100 * i, 199 + 100 * i);
			}
		});
		const auto result = read(disk, 3);
		check(result.found.size() == 3 && result.table.flags == partition_table::TRUNCATED,
			"gpt: more partitions than room: TRUNCATED");
	}
	{
		// A protective entry that doesn't start at sector 1 is no protective MBR
		Disk disk{4096};
		disk.entry(0, 0, 0, 0xEE, 2, 4000);
		const auto result = read(disk);
		check(result.table.scheme == partition_table::Scheme::MBR && result.found.size() == 1,
			"gpt: 0xEE not at sector 1 is an ordinary MBR entry");
	}
}

} // namespace

int main()
{
	test_crc32();
	test_mbr();
	test_logical();
	test_gpt();
	std::printf("partitions: %d checks, %d failed\n", checks, failed);
	return failed;
}
