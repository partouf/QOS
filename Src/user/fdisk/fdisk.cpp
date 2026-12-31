// fdisk: shows and changes a disk's partition table, MBR or GPT, through
// the module ata (Docs/Partitions.md). Not interactive: the command is in
// the arguments.
//   fdisk DISK                       the table, its partitions and the free space
//   fdisk DISK new mbr|gpt           a new empty table in place of the one there
//   fdisk DISK add START|free SIZE|rest TYPE [NAME] [active]
//   fdisk DISK remove N
//   fdisk DISK type N TYPE
//   fdisk DISK active N [off]
// DISK is ata's number (bin/partitions lists them), N a partition's
// number. START and SIZE are sectors, or bytes with K, M, G or T (binary:
// 1M is 2048 sectors); "free" is the first free gap with room, from a 1MB
// boundary, "rest" as far as that gap goes. TYPE is a name (fdisk alone
// lists them), a hex byte (MBR) or a GUID (GPT); NAME is for GPT. A change
// is in effect when fdisk ends. Changes need clearance 3 or lower (ata's
// exports): run from a daemon (probed) or a privileged user. Exit codes: 0
// done, 1 no such disk or partition, 2 wrong arguments, 3 refused (the
// reason printed), 4 no room for the partition.
#include "free_space.h"
#include "partition_types.h"

#include "qos/guid.h"
#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace fdisk::detail {

constexpr int DONE = 0;
constexpr int NOT_FOUND = 1;
constexpr int WRONG_ARGUMENTS = 2;
constexpr int REFUSED = 3;
constexpr int NO_ROOM = 4;

constexpr std::uint64_t GPT_ENTRY_SECTORS = 32;
constexpr std::uint64_t MBR_REACH = std::uint64_t{1} << 32;
constexpr std::uint64_t GPT_LEGACY_BOOTABLE = 1u << 2;	// what "active" sets on GPT

void print_usage()
{
	qos::runtime::print(qos::runtime::stream::err(),
		"usage: fdisk DISK\n"
		"       fdisk DISK new mbr|gpt\n"
		"       fdisk DISK add START|free SIZE|rest TYPE [NAME] [active]\n"
		"       fdisk DISK remove N\n"
		"       fdisk DISK type N TYPE\n"
		"       fdisk DISK active N [off]\n"
		"types:");
	partition_types::print_names(qos::runtime::stream::err());
	qos::runtime::print(qos::runtime::stream::err(), ", a hex byte (MBR) or a GUID (GPT)\n");
}

std::optional<std::uint64_t> parse_number(const std::string_view text)
{
	if (text.empty()) {
		return std::nullopt;
	}
	std::uint64_t value = 0;
	for (const char c : text) {
		if (c < '0' || c > '9' || value > (UINT64_MAX - 9) / 10) {
			return std::nullopt;
		}
		value = value * 10 + static_cast<std::uint64_t>(c - '0');
	}
	return value;
}

// "2048" sectors, or "512K", "64M", "8G", "1T" bytes, in sectors (whole ones)
std::optional<std::uint64_t> parse_sectors(std::string_view text)
{
	std::uint32_t shift = 0;	// of bytes, then / 512
	if (!text.empty()) {
		switch (text.back()) {
		case 'K': case 'k': shift = 10; break;
		case 'M': case 'm': shift = 20; break;
		case 'G': case 'g': shift = 30; break;
		case 'T': case 't': shift = 40; break;
		default: break;
		}
	}
	if (shift == 0) {
		return parse_number(text);
	}
	text.remove_suffix(1);
	const auto value = parse_number(text);
	if (!value || *value > (UINT64_MAX >> shift)) {
		return std::nullopt;
	}
	return (*value << shift) / 512;
}

// "64MB" or "512KB": sectors in the largest unit that keeps it whole-ish
std::string size_text(const std::uint64_t sectors)
{
	constexpr std::string_view UNITS[] = {"KB", "MB", "GB", "TB"};
	std::uint64_t value = sectors / 2;
	std::uint32_t unit = 0;
	while (value >= 10 * 1024 && unit + 1 < std::size(UNITS)) {
		value /= 1024;
		++unit;
	}
	return std::to_string(value).append(UNITS[unit]);
}

std::string_view reason(const ata::Change change)
{
	switch (change) {
	case ata::Change::DONE: return "done"sv;
	case ata::Change::NO_DISK: return "no such disk"sv;
	case ata::Change::READ_ONLY: return "the disk is only read (its driver can't write, or QOS booted from memory: allow_writes first)"sv;
	case ata::Change::UNREADABLE: return "the table's sectors can't be read"sv;
	case ata::Change::WRITE_FAILED: return "writing the disk failed"sv;
	case ata::Change::NO_TABLE: return "the disk has no partition table: fdisk DISK new mbr|gpt"sv;
	case ata::Change::NO_SUCH_PARTITION: return "no such partition"sv;
	case ata::Change::OUT_OF_BOUNDS: return "outside the disk or the table's usable area"sv;
	case ata::Change::OVERLAPS: return "it overlaps another partition"sv;
	case ata::Change::NO_FREE_ENTRY: return "the table has no free entry"sv;
	case ata::Change::LOGICAL: return "logical partitions and their extended partition can't be changed"sv;
	case ata::Change::BAD_TYPE: return "that type can't be used here"sv;
	case ata::Change::BAD_NAME: return "a GPT name is ASCII, at most 36 characters"sv;
	case ata::Change::DISK_TOO_SMALL: return "the disk is too small for a GPT"sv;
	case ata::Change::HOLDS_ROOT: return "it would change the root's file system or its partition"sv;
	case ata::Change::MOUNTED: return "it would change a mounted volume or its partition"sv;
	case ata::Change::NO_RANDOMNESS: return "no random numbers for its GUIDs"sv;
	case ata::Change::NOT_WHOLE_BLOCKS: return "this disk has blocks of more than 512 bytes: the start and size must be whole ones (4096 bytes: multiples of 8 sectors)"sv;
	case ata::Change::BAD_REQUEST: return "a request ata doesn't understand"sv;
	}
	return "refused"sv;
}

int exit_code_of(const ata::Change change)
{
	if (change == ata::Change::DONE) {
		return DONE;
	}
	if (change == ata::Change::NO_DISK || change == ata::Change::NO_SUCH_PARTITION) {
		return NOT_FOUND;
	}
	return REFUSED;
}

// "fdisk: done_text", or "fdisk: command: why not"
int report(const ata::Change change, const std::string_view command, const std::string_view done_text)
{
	if (change == ata::Change::DONE) {
		qos::runtime::println("fdisk: {}", done_text);
	} else {
		qos::runtime::println(qos::runtime::stream::err(), "fdisk: {}: {}", command, reason(change));
	}
	return exit_code_of(change);
}

// A disk's table and partitions, and the root's sectors if they are on it
struct Disk {
	std::uint32_t number;
	ata::Table table;
	std::uint64_t block_sectors;
	std::vector<ata::Partition> partitions;
	std::optional<free_space::Range> root;
};

std::optional<Disk> read_disk(const std::uint32_t number)
{
	const auto id = static_cast<ata::Disk>(number);
	Disk disk{number, {}, ata::block_sectors(id), {}, std::nullopt};
	if (number >= ata::DISKS || ata::sectors(id) == 0 || !ata::table(id, disk.table)) {
		return std::nullopt;
	}
	for (std::uint32_t index = 0; index < disk.table.count; ++index) {
		ata::Partition partition;
		if (ata::partition(id, index, partition)) {
			disk.partitions.push_back(partition);
		}
	}
	fs::Root root{};
	if (fs::root(root) && root.kind != fs::RootKind::QOS_MEMORY && root.disk == number) {
		disk.root = free_space::Range{root.first_sector, root.sectors};
	}
	return disk;
}

// Where partitions may lie: past block 0 on MBR (as far as 32 bits reach),
// between the GPT's own blocks at both ends
free_space::Range usable_area(const Disk &disk)
{
	const auto sectors = disk.table.disk_sectors;
	const auto block = disk.block_sectors;
	if (disk.table.scheme == ata::Scheme::GPT) {
		const auto at_end = block + (GPT_ENTRY_SECTORS + block - 1) / block * block;	// a header and the entries
		const auto at_start = block + at_end;	// the protective MBR too
		return sectors > at_start + at_end ? free_space::Range{at_start, sectors - at_start - at_end} : free_space::Range{0, 0};
	}
	return free_space::Range{block, std::min(sectors, MBR_REACH * block) - block};
}

std::vector<free_space::Range> free_gaps(const Disk &disk)
{
	std::vector<free_space::Range> taken;
	for (const auto &partition : disk.partitions) {
		taken.push_back(free_space::Range{partition.first_sector, partition.sectors});
	}
	if (disk.root) {
		taken.push_back(*disk.root);
	}
	return free_space::gaps(usable_area(disk), taken);
}

bool overlaps(const ata::Partition &partition, const free_space::Range &range)
{
	return partition.first_sector < range.end() && range.first < partition.first_sector + partition.sectors;
}

int show(const Disk &disk)
{
	const auto &table = disk.table;
	char model[40];
	const auto length = ata::model(static_cast<ata::Disk>(disk.number), model);
	qos::runtime::print("disk {}: {}, {} sectors ({}", disk.number,
		std::string_view{model, std::min<std::size_t>(length, sizeof(model))}, table.disk_sectors,
		size_text(table.disk_sectors));
	if (table.scheme == ata::Scheme::GPT) {
		char guid[36];
		qos::format_guid(table.disk_guid, guid);
		qos::runtime::println("), GPT {}", std::string_view{guid, sizeof(guid)});
	} else if (table.scheme == ata::Scheme::MBR) {
		qos::runtime::println("), MBR, signature 0x{:08X}", table.disk_signature);
	} else {
		qos::runtime::println("), no partition table");
	}
	if (disk.root) {
		qos::runtime::println("  the root's file system: sectors {} to {}", disk.root->first, disk.root->end() - 1);
	}
	for (const auto &partition : disk.partitions) {
		qos::runtime::print("  {:>4} {:>12} {:>12} {:>8}", partition.number, partition.first_sector,
			partition.first_sector + partition.sectors - 1, size_text(partition.sectors));
		if (table.scheme == ata::Scheme::GPT) {
			const auto name = partition_types::gpt_name(partition.type_guid);
			char guid[36];
			qos::format_guid(partition.type_guid, guid);
			qos::runtime::print("  {}", name.empty() ? std::string_view{guid, sizeof(guid)} : name);
			qos::runtime::print(" \"{}\"", std::string_view{partition.name, partition.name_length});
		} else {
			const auto name = partition_types::mbr_name(partition.mbr_type);
			qos::runtime::print("  0x{:02X} {}", partition.mbr_type, name);
		}
		const bool is_active = (partition.flags & ata::PARTITION_ACTIVE) != 0
			|| (partition.attributes & GPT_LEGACY_BOOTABLE) != 0;
		qos::runtime::print("{}{}{}", is_active ? ", active"sv : ""sv,
			(partition.flags & ata::PARTITION_LOGICAL) != 0 ? ", logical"sv : ""sv,
			disk.root && overlaps(partition, *disk.root) ? ", holds the root"sv : ""sv);
		qos::runtime::print("\n");
	}
	if (table.scheme == ata::Scheme::NONE) {
		return DONE;
	}
	for (const auto &gap : free_gaps(disk)) {
		if (gap.sectors >= free_space::ALIGNMENT) {
			qos::runtime::println("  free {:>12} {:>12} {:>8}", gap.first, gap.end() - 1, size_text(gap.sectors));
		}
	}
	return DONE;
}

int create(const Disk &disk, const std::string_view scheme_name)
{
	const auto scheme = scheme_name == "mbr"sv ? ata::Scheme::MBR : scheme_name == "gpt"sv ? ata::Scheme::GPT : ata::Scheme::NONE;
	if (scheme == ata::Scheme::NONE) {
		print_usage();
		return WRONG_ARGUMENTS;
	}
	return report(ata::create_table(static_cast<ata::Disk>(disk.number), scheme), "new", "a new, empty table");
}

// fdisk DISK add START|free SIZE|rest TYPE [NAME] [active]
int add(const Disk &disk, const qos::runtime::Arguments arguments)
{
	const auto start_argument = arguments[2];
	const auto size_argument = arguments[3];
	const auto type = partition_types::parse(arguments[4]);
	auto name = arguments[5];
	auto active = arguments[6];
	if (name == "active"sv && active.empty()) {
		active = name;
		name = {};
	}
	const auto size = size_argument == "rest"sv ? std::optional<std::uint64_t>{0} : parse_sectors(size_argument);
	const auto start = start_argument == "free"sv ? std::nullopt : parse_sectors(start_argument);
	if (!type || !size || (start_argument != "free"sv && !start) || (!active.empty() && active != "active"sv)
		|| arguments.size() > 7 || name.size() > sizeof(ata::NewPartition::name)) {
		print_usage();
		return WRONG_ARGUMENTS;
	}
	ata::NewPartition partition{};
	if (start) {
		const auto gaps = free_gaps(disk);
		const auto gap = std::ranges::find_if(gaps, [&](const auto &free) { return free.first <= *start && *start < free.end(); });
		partition.first_sector = *start;
		partition.sectors = *size != 0 ? *size : gap != gaps.end() ? gap->end() - *start : 0;
	} else {
		const auto fit = free_space::first_fit(free_gaps(disk), *size);
		if (!fit) {
			qos::runtime::println(qos::runtime::stream::err(), "fdisk: no free gap with room for it");
			return NO_ROOM;
		}
		partition.first_sector = fit->first;
		partition.sectors = fit->sectors;
	}
	partition.mbr_type = type->mbr_type;
	std::ranges::copy(type->guid, partition.type_guid);
	partition.flags = active.empty() ? 0 : ata::PARTITION_ACTIVE;
	partition.name_length = static_cast<std::uint8_t>(name.size());
	std::ranges::copy(name, partition.name);
	const auto change = ata::add_partition(static_cast<ata::Disk>(disk.number), partition);
	if (change == ata::Change::DONE) {
		qos::runtime::println("fdisk: added, sectors {} to {} ({})", partition.first_sector,
			partition.first_sector + partition.sectors - 1, size_text(partition.sectors));
		return DONE;
	}
	return report(change, "add", "added");
}

int remove(const Disk &disk, const std::uint32_t number)
{
	return report(ata::drop_partition(static_cast<ata::Disk>(disk.number), number), "remove", "removed");
}

int change_type(const Disk &disk, const std::uint32_t number, const std::string_view type_text)
{
	const auto type = partition_types::parse(type_text);
	if (!type) {
		print_usage();
		return WRONG_ARGUMENTS;
	}
	ata::PartitionType partition_type{};
	std::ranges::copy(type->guid, partition_type.type_guid);
	partition_type.mbr_type = type->mbr_type;
	return report(ata::set_type(static_cast<ata::Disk>(disk.number), number, partition_type), "type", "type changed");
}

int change_active(const Disk &disk, const std::uint32_t number, const std::string_view off)
{
	if (!off.empty() && off != "off"sv) {
		print_usage();
		return WRONG_ARGUMENTS;
	}
	return report(ata::set_active(static_cast<ata::Disk>(disk.number), number, off.empty()), "active",
		off.empty() ? "made active"sv : "no longer active"sv);
}

} // namespace fdisk::detail

int main()
{
	namespace detail = fdisk::detail;
	const auto arguments = qos::runtime::arguments();
	const auto number = detail::parse_number(arguments[0]);
	if (!number) {
		detail::print_usage();
		return detail::WRONG_ARGUMENTS;
	}
	const auto disk = detail::read_disk(static_cast<std::uint32_t>(std::min<std::uint64_t>(*number, ata::DISKS)));
	if (!disk) {
		qos::runtime::println(qos::runtime::stream::err(), "fdisk: no disk {}", *number);
		return detail::NOT_FOUND;
	}
	const auto command = arguments[1];
	if (command.empty()) {
		return detail::show(*disk);
	}
	if (qos::runtime::clearance() > programs::CLEARANCE_PRIVILEGED_USERS) {
		qos::runtime::println(qos::runtime::stream::err(),
			"fdisk: changing a partition table requires clearance {}; this program has clearance {}",
			programs::CLEARANCE_PRIVILEGED_USERS, qos::runtime::clearance());
		return detail::REFUSED;
	}
	const auto partition = detail::parse_number(arguments[2]);
	const auto partition_number = static_cast<std::uint32_t>(std::min<std::uint64_t>(partition.value_or(0), UINT32_MAX));
	if (command == "new"sv && arguments.size() == 3) {
		return detail::create(*disk, arguments[2]);
	}
	if (command == "add"sv && arguments.size() >= 5) {
		return detail::add(*disk, arguments);
	}
	if (command == "remove"sv && partition && arguments.size() == 3) {
		return detail::remove(*disk, partition_number);
	}
	if (command == "type"sv && partition && arguments.size() == 4) {
		return detail::change_type(*disk, partition_number, arguments[3]);
	}
	if (command == "active"sv && partition && arguments.size() <= 4) {
		return detail::change_active(*disk, partition_number, arguments[3]);
	}
	detail::print_usage();
	return detail::WRONG_ARGUMENTS;
}
