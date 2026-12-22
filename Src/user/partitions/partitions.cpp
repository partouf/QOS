// partitions: every disk the module ata has and its partition table (MBR,
// GPT or none), a line per partition: its number, first sector, size, and
// type (by name where known), GPT names and GUIDs. "partitions -v" adds
// each partition's unique GUID and GPT attributes. The partition that holds
// the root's file system (fs::root: it overlaps its sectors) is marked
// "holds the root". The free space between and after the partitions
// follows, a line per gap of 1MB or more (smaller ones are alignment), as
// does a disk without a table. Exits with 0.
#include "qos/guid.h"
#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <utility>
#include <cstdint>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace partitions::detail {

struct MbrType {
	std::uint8_t type;
	std::string_view name;
};

constexpr MbrType MBR_TYPES[] = {
	{0x01, "FAT12"}, {0x04, "FAT16 (< 32MB)"}, {0x06, "FAT16"}, {0x07, "NTFS/exFAT"}, {0x0B, "FAT32 (CHS)"},
	{0x0C, "FAT32 (LBA)"}, {0x0E, "FAT16 (LBA)"}, {0x27, "Windows recovery (hidden)"}, {0x7F, "QOS"}, {0x82, "Linux swap"}, {0x83, "Linux"}, {0x8E, "Linux LVM"},
	{0xEF, "EFI system"}, {0xFD, "Linux RAID"},
};

struct GptType {
	std::string_view guid;	// as format_guid writes it
	std::string_view name;
};

constexpr GptType GPT_TYPES[] = {
	{"C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "EFI system"},
	{"21686148-6449-6E6F-744E-656564454649", "BIOS boot"},
	{"EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", "Microsoft basic data"},
	{"E3C9E316-0B5C-4DB8-817D-F92DF00215AE", "Microsoft reserved"},
	{"DE94BBA4-06D1-4D40-A16A-BFD50179D6AC", "Windows recovery"},
	{"0FC63DAF-8483-4772-8E79-3D69D8477DE4", "Linux file system"},
	{"0657FD6D-A4AB-43C4-84E5-0933C84B4F4F", "Linux swap"},
	{"E6D6D379-F507-44C2-A23C-238F2A3DF928", "Linux LVM"},
	{"4F68BCE3-E8CD-4DB1-96E7-FBCAF984B709", "Linux root (x86-64)"},
	{"024DEE41-33E7-11D3-9D69-0008C781F39F", "MBR partition scheme"},
};

std::string_view mbr_type_name(const std::uint8_t type)
{
	const auto *found = std::ranges::find(MBR_TYPES, type, &MbrType::type);
	return found != std::end(MBR_TYPES) ? found->name : "unknown"sv;
}

std::string_view gpt_type_name(const std::string_view guid)
{
	const auto *found = std::ranges::find(GPT_TYPES, guid, &GptType::guid);
	return found != std::end(GPT_TYPES) ? found->name : "unknown"sv;
}

std::string_view scheme_name(const ata::Scheme scheme)
{
	return scheme == ata::Scheme::MBR ? "MBR"sv : scheme == ata::Scheme::GPT ? "GPT"sv : "no partition table"sv;
}

// "64MB" or "512KB": sectors in the largest unit that keeps it whole-ish
void print_size(const std::uint64_t sectors)
{
	constexpr std::string_view UNITS[] = {"KB", "MB", "GB", "TB"};
	std::uint64_t value = sectors / 2;	// KB
	std::uint32_t unit = 0;
	while (value >= 10 * 1024 && unit + 1 < std::size(UNITS)) {
		value /= 1024;
		++unit;
	}
	qos::runtime::print("{}{}", value, UNITS[unit]);
}

void print_flags(const std::uint32_t flags)
{
	constexpr struct {
		std::uint32_t flag;
		std::string_view text;
	} FLAGS[] = {
		{ata::GPT_FROM_BACKUP, "the primary GPT is bad, read from the backup"},
		{ata::GPT_BACKUP_BAD, "the backup GPT is bad"},
		{ata::GPT_INVALID, "a protective MBR without a valid GPT"},
		{ata::HYBRID_MBR, "a hybrid MBR"},
		{ata::ENTRIES_SKIPPED, "entries skipped (outside the disk or overlapping)"},
		{ata::EBR_CHAIN_BROKEN, "the chain of logical partitions is broken"},
		{ata::TRUNCATED, "more partitions than listed"},
	};
	for (const auto &flag : FLAGS) {
		if ((flags & flag.flag) != 0) {
			qos::runtime::println("  note: {}", flag.text);
		}
	}
}

// Whether partition, on disk number, overlaps the root's file system
bool holds_root(const std::uint32_t disk, const ata::Partition &partition, const fs::Root *root)
{
	return root != nullptr && root->kind != fs::RootKind::QOS_MEMORY && root->disk == disk
		&& partition.first_sector < std::uint64_t{root->first_sector} + root->sectors
		&& root->first_sector < partition.first_sector + partition.sectors;
}

void print_partition(const ata::Table &table, const ata::Partition &partition, const bool is_verbose,
	const bool is_root)
{
	qos::runtime::print("  {:3} start {:10} size {:10} (", partition.number, partition.first_sector, partition.sectors);
	print_size(partition.sectors);
	qos::runtime::print(") ");
	if (table.scheme == ata::Scheme::GPT) {
		char guid[36];
		qos::format_guid(partition.type_guid, guid);
		const std::string_view type{guid, sizeof(guid)};
		qos::runtime::print("{} \"{}\"", gpt_type_name(type), std::string_view{partition.name, partition.name_length});
		if (is_verbose) {
			char unique[36];
			qos::format_guid(partition.unique_guid, unique);
			qos::runtime::print("\n        type {}\n        guid {}, attributes 0x{:016X}", type,
				std::string_view{unique, sizeof(unique)}, partition.attributes);
		}
	} else {
		qos::runtime::print("{} (0x{:02X})", mbr_type_name(partition.mbr_type), partition.mbr_type);
		if ((partition.flags & ata::PARTITION_ACTIVE) != 0) {
			qos::runtime::print(", active");
		}
		if ((partition.flags & ata::PARTITION_LOGICAL) != 0) {
			qos::runtime::print(", logical");
		}
	}
	if (is_root) {
		qos::runtime::print(", holds the root");
	}
	qos::runtime::print("\n");
}

// Where partitions may lie: past the table at the start, and on GPT
// before its backup at the end (the GPT reserves 33 sectors each side
// beyond the protective MBR)
struct Usable {
	std::uint64_t first;
	std::uint64_t end;	// one past the last
};

Usable usable_area(const ata::Table &table)
{
	constexpr std::uint64_t GPT_RESERVED = 34;	// MBR, header and 32 sectors of entries
	if (table.scheme == ata::Scheme::GPT) {
		return {GPT_RESERVED, table.disk_sectors > GPT_RESERVED - 1 ? table.disk_sectors - (GPT_RESERVED - 1) : 0};
	}
	return {table.scheme == ata::Scheme::NONE ? 0u : 1u, table.disk_sectors};
}

void print_free(const std::uint64_t first, const std::uint64_t end)
{
	constexpr std::uint64_t SMALLEST = 2048;	// 1MB: less is alignment padding
	if (end <= first || end - first < SMALLEST) {
		return;
	}
	qos::runtime::print("      free start {:10} size {:10} (", first, end - first);
	print_size(end - first);
	qos::runtime::print(")\n");
}

// The gaps between the partitions (in any order) within the usable area
void print_free_space(const ata::Table &table, std::vector<ata::Partition> partitions)
{
	std::ranges::sort(partitions, {}, &ata::Partition::first_sector);
	const auto area = usable_area(table);
	auto at = area.first;
	for (const auto &partition : partitions) {
		print_free(at, std::min(partition.first_sector, area.end));
		at = std::max(at, partition.first_sector + partition.sectors);
	}
	print_free(at, area.end);
}

} // namespace partitions::detail

int main()
{
	namespace detail = partitions::detail;
	const bool is_verbose = std::ranges::contains(qos::runtime::arguments(), "-v"sv);
	fs::Root root_found{};
	const fs::Root *root = fs::root(root_found) ? &root_found : nullptr;
	std::uint32_t disks = 0;
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		const auto disk = static_cast<ata::Disk>(number);
		ata::Table table;
		if (ata::sectors(disk) == 0 || !ata::table(disk, table)) {
			continue;
		}
		const auto sectors = table.disk_sectors;
		++disks;
		char model[40];
		const auto length = ata::model(disk, model);
		qos::runtime::print("disk {}: {}, {} sectors (", number,
			std::string_view{model, length < sizeof(model) ? length : sizeof(model)}, sectors);
		detail::print_size(sectors);
		qos::runtime::print("), {}", detail::scheme_name(table.scheme));
		if (table.scheme == ata::Scheme::GPT) {
			char guid[36];
			qos::format_guid(table.disk_guid, guid);
			qos::runtime::print(" {}", std::string_view{guid, sizeof(guid)});
		} else if (table.scheme == ata::Scheme::MBR) {
			qos::runtime::print(" signature 0x{:08X}", table.disk_signature);
		}
		qos::runtime::print("\n");
		detail::print_flags(table.flags);
		std::vector<ata::Partition> listed;
		for (std::uint32_t index = 0; index < table.count; ++index) {
			ata::Partition partition;
			if (ata::partition(disk, index, partition)) {
				detail::print_partition(table, partition, is_verbose, detail::holds_root(number, partition, root));
				listed.push_back(partition);
			}
		}
		detail::print_free_space(table, std::move(listed));
	}
	if (disks == 0) {
		qos::runtime::println("partitions: no disks");
	}
	return 0;
}
