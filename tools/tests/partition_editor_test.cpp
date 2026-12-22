// Host test of the partition table editor (Src/modules/ata/partition_editor.h;
// tools/tests/run.sh): tables made, changed and refused on disks in memory,
// then read back with the module's reader. Tables it writes checked by
// sfdisk and sgdisk: tools/tests/partitions.sh.
#include "partition_editor.h"
#include "partition_table.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace partition_table = qos::storage::partition_table;
namespace partition_editor = qos::storage::partition_editor;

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
constexpr std::uint64_t DISK_SECTORS = 131072;	// 64MB

class Disk final : public partition_table::SectorReader {
public:
	explicit Disk(const std::uint64_t sectors) : bytes_(sectors * SECTOR) {}

	std::uint64_t sectors() const override { return bytes_.size() / SECTOR; }
	bool read(const std::uint64_t lba, std::uint8_t *sector) override
	{
		if (lba >= sectors()) {
			return false;
		}
		std::memcpy(sector, at(lba), SECTOR);
		return true;
	}
	std::uint8_t *at(const std::uint64_t lba) { return bytes_.data() + lba * SECTOR; }

	void write(const std::vector<partition_editor::Run> &runs)
	{
		for (const auto &run : runs) {
			std::memcpy(at(run.first_sector), run.bytes.data(), run.bytes.size());
		}
	}

private:
	std::vector<std::uint8_t> bytes_;
};

struct Read {
	partition_table::Table table;
	std::vector<partition_table::Partition> found;
};

Read read(Disk &disk)
{
	Read result{{}, std::vector<partition_table::Partition>(partition_table::MAX_PARTITIONS)};
	result.table = partition_table::read(disk, result.found);
	result.found.resize(result.table.count);
	return result;
}

constexpr std::uint8_t LINUX_GUID[16] = {0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47, 0x8E, 0x79, 0x3D, 0x69,
	0xD8, 0x47, 0x7D, 0xE4};

partition_editor::NewPartition gpt_partition(const std::uint64_t first, const std::uint64_t sectors,
	const std::string_view name, const std::uint8_t unique)
{
	partition_editor::NewPartition partition{};
	partition.first_sector = first;
	partition.sectors = sectors;
	std::memcpy(partition.type_guid, LINUX_GUID, 16);
	std::memset(partition.unique_guid, unique, 16);
	partition_editor::mark_random_guid(partition.unique_guid);
	partition.name = name;
	return partition;
}

partition_editor::NewPartition mbr_partition(const std::uint64_t first, const std::uint64_t sectors,
	const std::uint8_t type, const bool is_active = false)
{
	partition_editor::NewPartition partition{};
	partition.first_sector = first;
	partition.sectors = sectors;
	partition.mbr_type = type;
	partition.is_active = is_active;
	return partition;
}

// A change made and written to disk, as the module ata does
partition_editor::Result change(Disk &disk, const auto &edit)
{
	partition_editor::Editor editor;
	const auto loaded = editor.load(disk);
	if (loaded != partition_editor::Result::DONE) {
		return loaded;
	}
	const auto result = edit(editor);
	if (result == partition_editor::Result::DONE) {
		disk.write(editor.runs());
	}
	return result;
}

void test_gpt()
{
	Disk disk{DISK_SECTORS};
	std::uint8_t disk_guid[16];
	std::memset(disk_guid, 0x5A, 16);
	partition_editor::mark_random_guid(disk_guid);
	check(change(disk, [&](auto &editor) { return editor.create_gpt(disk_guid); }) == partition_editor::Result::DONE, "gpt: created");
	auto now = read(disk);
	check(now.table.scheme == partition_table::Scheme::GPT && now.table.count == 0 && now.table.flags == 0,
		"gpt: a new one reads as an empty GPT, both copies valid");
	check(disk_guid[7] >> 4 == 4 && (disk_guid[8] & 0xC0) == 0x80, "gpt: a random GUID's version and variant");

	std::uint32_t number = 0;
	check(change(disk, [&](auto &editor) { return editor.add(gpt_partition(2048, 20480, "first", 1), number); })
			== partition_editor::Result::DONE && number == 1, "gpt: partition 1 added");
	check(change(disk, [&](auto &editor) { return editor.add(gpt_partition(22528, 40960, "second", 2), number); })
			== partition_editor::Result::DONE && number == 2, "gpt: partition 2 added");
	now = read(disk);
	check(now.table.count == 2 && now.table.flags == 0 && now.found[1].first_sector == 22528
		&& now.found[1].sectors == 40960 && std::string_view{now.found[1].name, now.found[1].name_length} == "second"
		&& std::memcmp(now.found[1].type_guid, LINUX_GUID, 16) == 0 && std::memcmp(now.table.disk_guid, disk_guid, 16) == 0,
		"gpt: both read back, with name, type and the disk's GUID");

	check(change(disk, [&](auto &editor) { return editor.add(gpt_partition(30000, 100, "x", 3), number); })
			== partition_editor::Result::OVERLAPS, "gpt: overlapping refused");
	check(change(disk, [&](auto &editor) { return editor.add(gpt_partition(33, 100, "x", 3), number); })
			== partition_editor::Result::OUT_OF_BOUNDS, "gpt: before the first usable sector refused");
	check(change(disk, [&](auto &editor) { return editor.add(gpt_partition(DISK_SECTORS - 40, 10, "x", 3), number); })
			== partition_editor::Result::OUT_OF_BOUNDS, "gpt: over the backup array refused");
	check(change(disk, [&](auto &editor) {
		return editor.add(gpt_partition(70000, 100, "a name of more than thirty-six characters", 3), number);
	}) == partition_editor::Result::BAD_NAME, "gpt: a name of 37 characters refused");
	check(change(disk, [&](auto &editor) {
		auto partition = gpt_partition(70000, 100, "x", 3);
		std::memset(partition.type_guid, 0, 16);
		return editor.add(partition, number);
	}) == partition_editor::Result::BAD_TYPE, "gpt: a zero type refused");

	check(change(disk, [&](auto &editor) { return editor.set_active(2, true); }) == partition_editor::Result::DONE
		&& read(disk).found[1].attributes == partition_editor::GPT_LEGACY_BOOTABLE, "gpt: active sets attribute bit 2");
	partition_editor::PartitionType type{};
	std::memset(type.guid, 0x11, 16);
	check(change(disk, [&](auto &editor) { return editor.set_type(1, type); }) == partition_editor::Result::DONE
		&& read(disk).found[0].type_guid[0] == 0x11, "gpt: type changed");
	check(change(disk, [&](auto &editor) { return editor.remove(1); }) == partition_editor::Result::DONE, "gpt: partition 1 removed");
	now = read(disk);
	check(now.table.count == 1 && now.found[0].number == 2 && now.table.flags == 0, "gpt: partition 2 keeps its number");
	check(change(disk, [&](auto &editor) { return editor.remove(1); }) == partition_editor::Result::NO_SUCH_PARTITION,
		"gpt: removing an unused entry refused");

	// The primary header destroyed: loaded from the backup, both written again
	std::memset(disk.at(1), 0, SECTOR);
	check(read(disk).table.flags == partition_table::GPT_FROM_BACKUP, "gpt: primary destroyed");
	check(change(disk, [&](auto &editor) { return editor.add(gpt_partition(2048, 2048, "back", 4), number); })
			== partition_editor::Result::DONE && number == 1, "gpt: added to a table loaded from its backup");
	now = read(disk);
	check(now.table.flags == 0 && now.table.count == 2, "gpt: the primary restored");

	// leaves_alone: the GPT's own sectors and changed partitions
	partition_editor::Editor editor;
	check(editor.load(disk) == partition_editor::Result::DONE && editor.remove(2) == partition_editor::Result::DONE, "gpt: remove 2 in memory");
	check(!editor.leaves_alone(30000, 10) && editor.leaves_alone(2048, 2048) && !editor.leaves_alone(5, 1)
		&& !editor.leaves_alone(DISK_SECTORS - 1, 1), "gpt: leaves_alone sees the removed partition and the GPT's sectors");
}

void test_mbr()
{
	Disk disk{DISK_SECTORS};
	std::memset(disk.at(0), 0xC3, 0x1B8);	// boot code
	std::uint32_t number_unused = 0;
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(2048, 100, 0x83), number_unused); })
			== partition_editor::Result::NO_TABLE, "mbr: nothing to add to without a table");
	check(change(disk, [](auto &editor) { return editor.create_mbr(0x12345678); }) == partition_editor::Result::DONE, "mbr: created");
	check(disk.at(0)[0] == 0xC3 && disk.at(0)[0x1B7] == 0xC3 && disk.at(0)[0x1B8] == 0x78 && disk.at(0)[510] == 0x55,
		"mbr: boot code kept, signature written");
	std::uint32_t number = 0;
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(2048, 20480, 0x0C, true), number); })
			== partition_editor::Result::DONE && number == 1, "mbr: partition 1");
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(22528, 20480, 0x83, true), number); })
			== partition_editor::Result::DONE && number == 2, "mbr: partition 2, active");
	auto now = read(disk);
	check(now.table.scheme == partition_table::Scheme::MBR && now.table.count == 2 && now.table.disk_signature == 0x12345678
		&& now.found[0].flags == 0 && now.found[1].flags == partition_table::ACTIVE && now.found[1].mbr_type == 0x83,
		"mbr: read back; one active");
	check(disk.at(0)[0x1BE + 16 + 1] == 0x66 && disk.at(0)[0x1BE + 16 + 2] == 0x26 && disk.at(0)[0x1BE + 16 + 3] == 0x01,
		"mbr: CHS of sector 22528 (head 102, sector 38, cylinder 1)");
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(0, 100, 0x83), number); }) == partition_editor::Result::OUT_OF_BOUNDS,
		"mbr: sector 0 refused");
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(40000, 100, 0x83), number); }) == partition_editor::Result::OVERLAPS,
		"mbr: overlap refused");
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(DISK_SECTORS - 10, 11, 0x83), number); })
			== partition_editor::Result::OUT_OF_BOUNDS, "mbr: past the end refused");
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(50000, 10, 0x05), number); }) == partition_editor::Result::BAD_TYPE,
		"mbr: an extended type refused");
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(50000, 10, 0x83), number); }) == partition_editor::Result::DONE
		&& change(disk, [&](auto &editor) { return editor.add(mbr_partition(60000, 10, 0x83), number); }) == partition_editor::Result::DONE
		&& number == 4, "mbr: four entries");
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(70000, 10, 0x83), number); })
			== partition_editor::Result::NO_FREE_ENTRY, "mbr: a fifth refused");
	check(change(disk, [&](auto &editor) { return editor.remove(3); }) == partition_editor::Result::DONE
		&& change(disk, [&](auto &editor) { return editor.set_type(4, {{}, 0x07}); }) == partition_editor::Result::DONE
		&& change(disk, [&](auto &editor) { return editor.set_active(1, true); }) == partition_editor::Result::DONE, "mbr: remove, type, active");
	now = read(disk);
	check(now.table.count == 3 && now.found[2].number == 4 && now.found[2].mbr_type == 0x07
		&& now.found[0].flags == partition_table::ACTIVE && now.found[1].flags == 0, "mbr: read back after the changes");
	check(change(disk, [&](auto &editor) { return editor.create_mbr(1); }) == partition_editor::Result::DONE
		&& read(disk).table.scheme == partition_table::Scheme::NONE && disk.at(0)[0x1B8] == 0x78,
		"mbr: a new empty MBR keeps the signature");
}

void test_logical()
{
	Disk disk{DISK_SECTORS};
	auto *mbr = disk.at(0);
	mbr[0x1BE + 4] = 0x05;	// entry 1: extended, 10000+20000
	mbr[0x1BE + 8] = 0x10;
	mbr[0x1BE + 9] = 0x27;
	mbr[0x1BE + 12] = 0x20;
	mbr[0x1BE + 13] = 0x4E;
	mbr[510] = 0x55;
	mbr[511] = 0xAA;
	auto *ebr = disk.at(10000);	// one logical partition, 100 sectors from the EBR, 1000 long
	ebr[0x1BE + 4] = 0x83;
	ebr[0x1BE + 8] = 100;
	ebr[0x1BE + 12] = 0xE8;
	ebr[0x1BE + 13] = 0x03;
	ebr[510] = 0x55;
	ebr[511] = 0xAA;
	check(read(disk).found.size() == 1 && read(disk).found[0].number == 5, "logical: the test table");
	std::uint32_t number = 0;
	check(change(disk, [](auto &editor) { return editor.remove(5); }) == partition_editor::Result::LOGICAL, "logical: removing refused");
	check(change(disk, [](auto &editor) { return editor.remove(1); }) == partition_editor::Result::LOGICAL,
		"logical: removing their extended partition refused");
	check(change(disk, [](auto &editor) { return editor.set_type(5, {{}, 0x0C}); }) == partition_editor::Result::LOGICAL,
		"logical: a type refused");
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(20000, 100, 0x83), number); }) == partition_editor::Result::OVERLAPS,
		"logical: the extended partition is taken whole");
	check(change(disk, [&](auto &editor) { return editor.add(mbr_partition(40000, 100, 0x83), number); }) == partition_editor::Result::DONE
		&& number == 2 && read(disk).found.size() == 2, "logical: a primary added next to it, the logical one kept");
}

void test_replacing()
{
	// A GPT replaced by an MBR: its headers cleared
	Disk disk{DISK_SECTORS};
	std::uint8_t guid[16] = {1};
	std::uint32_t number = 0;
	check(change(disk, [&](auto &editor) { return editor.create_gpt(guid); }) == partition_editor::Result::DONE
		&& change(disk, [&](auto &editor) { return editor.create_mbr(7); }) == partition_editor::Result::DONE
		&& change(disk, [&](auto &editor) { return editor.add(mbr_partition(2048, 2048, 0x0C), number); }) == partition_editor::Result::DONE,
		"replacing: GPT, then MBR");
	check(read(disk).table.scheme == partition_table::Scheme::MBR && disk.at(1)[0] == 0 && disk.at(DISK_SECTORS - 1)[0] == 0,
		"replacing: the GPT headers are gone");

	// QOS's disk: its file system from sector 0 (65536 sectors), no table
	Disk qos{DISK_SECTORS};
	std::memset(qos.at(0), 0x90, 0x1BE);
	qos.at(0)[510] = 0x55;
	qos.at(0)[511] = 0xAA;
	std::memset(qos.at(1), 0xAB, SECTOR);
	partition_editor::Editor mbr;
	check(mbr.load(qos) == partition_editor::Result::DONE && mbr.create_mbr(9) == partition_editor::Result::DONE && mbr.leaves_alone(0, 65536),
		"qos disk: an MBR leaves QOS alone");
	check(mbr.add(mbr_partition(65536, 1000, 0x0C), number) == partition_editor::Result::DONE && mbr.leaves_alone(0, 65536),
		"qos disk: a partition past it too");
	check(mbr.add(mbr_partition(2048, 1000, 0x0C), number) == partition_editor::Result::DONE && !mbr.leaves_alone(0, 65536),
		"qos disk: one over it doesn't");
	partition_editor::Editor gpt;
	check(gpt.load(qos) == partition_editor::Result::DONE && gpt.create_gpt(guid) == partition_editor::Result::DONE && !gpt.leaves_alone(0, 65536),
		"qos disk: a GPT doesn't (its sectors 1-33)");
	check(gpt.create_gpt(guid) == partition_editor::Result::DONE, "small: a GPT made twice");
	Disk small{60};
	partition_editor::Editor tiny;
	check(tiny.load(small) == partition_editor::Result::DONE && tiny.create_gpt(guid) == partition_editor::Result::DISK_TOO_SMALL, "small: no GPT on 60 sectors");
}

} // namespace

int main()
{
	test_gpt();
	test_mbr();
	test_logical();
	test_replacing();
	std::printf("partition_editor: %d checks, %d failed\n", checks, failed);
	return failed;
}
