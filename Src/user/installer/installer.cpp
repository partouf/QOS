// installer [--erase] [--disk N]: QOS, as booted from the CD (the boot disk
// in memory: memdisk, tools/make_survey_disk.sh INSTALL=1), onto a disk
// of the machine, needing no keyboard (a server seen only through its
// console). The disk is the only one the module ata has, or disk N. What
// is on it is printed; one with partitions is left alone unless --erase.
// Then sbin/survey and sbin/installer are removed from the volume in memory
// (so the installed QOS doesn't run them at every boot; lost at restart
// anyway), the volume is written from sector 0 (its sectors 1 and up, then
// sector 0: QOS's boot code with a partition table whose entry 1 is QOS's,
// active, type 0x7F, sectors 1-65535, as tools/make_data_disk.sh makes
// it), flushed, read back and compared. No data partition (QOS can't make
// a FAT volume yet). Only for clearances 0-1 (it runs from sbin/survey as a
// daemon, with clearance 1 on the CD): ata::allow_writes, fs::root_sectors and
// ata's raw sector calls (raw_read, raw_write, raw_flush: clearances 0-1, and
// only while QOS runs from a disk in memory), so it needs no module probe
// and runs from release images too.
// Exits with 0 when installed, 1 when refused or failed, 2 for wrong
// arguments.
#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace installer::detail {

constexpr std::uint32_t SECTOR = 512;
constexpr std::uint32_t CHUNK_SECTORS = 128;	// written and compared 64KB at a time
constexpr std::uint32_t QOS_REACH = 65536;	// the QOS file system's sector numbers are 16 bits
// Sector 0's MBR layout (Src/boot.asm)
constexpr std::uint32_t SIGNATURE_OFFSET = 440;
constexpr std::uint32_t TABLE_OFFSET = 446;
constexpr std::uint32_t ENTRY_SIZE = 16;
constexpr std::uint8_t ACTIVE = 0x80;
constexpr std::uint8_t QOS_TYPE = 0x7F;

struct Options {
	bool is_erasing = false;
	std::optional<std::uint32_t> disk;
};

constexpr int INSTALLED = 0;
constexpr int REFUSED = 1;
constexpr int WRONG_ARGUMENTS = 2;

std::optional<Options> parsed_options()
{
	Options options;
	const auto arguments = qos::runtime::arguments();
	for (auto argument = arguments.begin(); argument != arguments.end(); ++argument) {
		if (*argument == "--erase"sv) {
			options.is_erasing = true;
		} else if (*argument == "--disk"sv && std::next(argument) != arguments.end()) {
			const std::string_view number = *++argument;
			std::uint32_t value = 0;
			const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), value);
			if (error != std::errc{} || end != number.data() + number.size() || value >= ata::DISKS) {
				return std::nullopt;
			}
			options.disk = value;
		} else {
			return std::nullopt;
		}
	}
	return options;
}

// Whether result is DONE; if not, a line saying what failed and why
bool is_done(const ata::RawResult result, const std::string_view what)
{
	if (result == ata::RawResult::DONE) {
		return true;
	}
	const auto reason = result == ata::RawResult::NO_DISK ? "no such disk"sv
		: result == ata::RawResult::NOT_FROM_MEMORY ? "refused: QOS doesn't run from a disk in memory"sv
		: result == ata::RawResult::NOT_ALLOWED ? "refused: the disk wasn't unlocked (allow_writes)"sv
		: result == ata::RawResult::BAD_REQUEST ? "not whole sectors within the disk"sv
		: "the disk failed"sv;
	qos::runtime::println("installer: {}: {}", what, reason);
	return false;
}

bool has_disk(const std::uint32_t number)
{
	return ata::sectors(static_cast<ata::Disk>(number)) != 0;
}

// The disk to install on: the one asked for, or the only one there is
std::optional<std::uint32_t> target_disk(const Options &options)
{
	if (options.disk) {
		if (!has_disk(*options.disk)) {
			qos::runtime::println("installer: there is no disk {}", *options.disk);
			return std::nullopt;
		}
		return options.disk;
	}
	std::vector<std::uint32_t> found;
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		if (has_disk(number)) {
			found.push_back(number);
		}
	}
	if (found.size() == 1) {
		return found.front();
	}
	if (found.empty()) {
		qos::runtime::println("installer: no disks (the module ata found none)");
	} else {
		qos::runtime::print("installer: {} disks (", found.size());
		for (const auto number : found) {
			qos::runtime::print("{}{}", number, number == found.back() ? "" : ", ");
		}
		qos::runtime::println("): say which with --disk N");
	}
	return std::nullopt;
}

// The disk's model, size and partitions, as bin/partitions shows them
void describe(const std::uint32_t number, const ata::Table &table)
{
	const auto disk = static_cast<ata::Disk>(number);
	std::vector<char> model(64);
	const auto length = std::min<std::size_t>(ata::model(disk, model), model.size());
	qos::runtime::println("installer: disk {}: {}, {} sectors ({}MB), {}", number, std::string_view{model.data(), length},
		table.disk_sectors, table.disk_sectors / 2048,
		table.scheme == ata::Scheme::MBR ? "MBR"sv : table.scheme == ata::Scheme::GPT ? "GPT"sv : "no partition table"sv);
	for (std::uint32_t index = 0; index < table.count; ++index) {
		ata::Partition partition;
		if (!ata::partition(disk, index, partition)) {
			continue;
		}
		qos::runtime::print("installer:   partition {} from sector {}, {} sectors ({}MB)", partition.number,
			partition.first_sector, partition.sectors, partition.sectors / 2048);
		if (table.scheme == ata::Scheme::GPT) {
			qos::runtime::println(" \"{}\"", std::string_view{partition.name, partition.name_length});
		} else {
			qos::runtime::println(" type 0x{:02X}{}", partition.mbr_type,
				(partition.flags & ata::PARTITION_ACTIVE) != 0 ? ", active"sv : ""sv);
		}
	}
}

// What the installed QOS must not run at every boot (startup runs
// sbin/survey when it is there)
bool remove_cd_programs()
{
	for (const auto path : {"sbin/survey"sv, "sbin/installer"sv}) {
		fs::Entry entry{};
		if (fs::status(path, entry) && !fs::remove(path)) {
			qos::runtime::println("installer: {} can't be removed from the volume in memory", path);
			return false;
		}
	}
	return true;
}

void put_le32(std::vector<char> &sector, const std::uint32_t offset, const std::uint32_t value)
{
	for (std::uint32_t i = 0; i < 4; ++i) {
		sector[offset + i] = static_cast<char>(value >> (8 * i));
	}
}

std::uint32_t le32(const std::vector<char> &sector, const std::uint32_t offset)
{
	std::uint32_t value = 0;
	for (std::uint32_t i = 0; i < 4; ++i) {
		value |= std::uint32_t{static_cast<std::uint8_t>(sector[offset + i])} << (8 * i);
	}
	return value;
}

// Sector 0 for the disk: the volume's boot code, the disk's signature as
// it was, entry 1 QOS's (CHS fields "past 1024 cylinders": LBA only)
std::optional<std::vector<char>> boot_sector(const std::uint32_t number, const std::uint32_t qos_sectors)
{
	std::vector<char> sector(SECTOR);
	std::vector<char> old(SECTOR);
	if (!fs::root_sectors(0, sector) || !is_done(ata::raw_read(static_cast<ata::Disk>(number), 0, old), "reading sector 0"sv)) {
		qos::runtime::println("installer: sector 0 (the volume's or the disk's) can't be read");
		return std::nullopt;
	}
	if (static_cast<std::uint8_t>(sector[510]) != 0x55 || static_cast<std::uint8_t>(sector[511]) != 0xAA) {
		qos::runtime::println("installer: the volume in memory has no boot sector");
		return std::nullopt;
	}
	put_le32(sector, SIGNATURE_OFFSET, le32(old, SIGNATURE_OFFSET));
	std::fill(sector.begin() + SIGNATURE_OFFSET + 4, sector.begin() + 510, '\0');
	constexpr std::uint8_t ENTRY[8] = {ACTIVE, 0xFE, 0xFF, 0xFF, QOS_TYPE, 0xFE, 0xFF, 0xFF};
	std::memcpy(sector.data() + TABLE_OFFSET, ENTRY, sizeof(ENTRY));
	put_le32(sector, TABLE_OFFSET + 8, 1);
	put_le32(sector, TABLE_OFFSET + 12, qos_sectors);
	static_assert(TABLE_OFFSET + 4 * ENTRY_SIZE == 510);
	return sector;
}

// The volume's sectors 1 and up onto the disk, then the old GPT's backup
// header (the disk's last sector) cleared, so no tool restores it
bool write_volume(const std::uint32_t number, const std::uint32_t volume_sectors, const bool had_gpt,
	const std::uint64_t disk_sectors)
{
	std::vector<char> chunk(CHUNK_SECTORS * SECTOR);
	std::uint32_t reported = 0;
	for (std::uint32_t lba = 1; lba < volume_sectors; lba += CHUNK_SECTORS) {
		const auto count = std::min(CHUNK_SECTORS, volume_sectors - lba);
		const std::span<char> part{chunk.data(), count * SECTOR};
		if (!fs::root_sectors(lba, part)) {
			qos::runtime::println("installer: the volume's sector {} can't be read", lba);
			return false;
		}
		if (!is_done(ata::raw_write(static_cast<ata::Disk>(number), lba, part), "writing"sv)) {
			qos::runtime::println("installer: writing sector {} of disk {} failed", lba, number);
			return false;
		}
		const auto percent = static_cast<std::uint32_t>(std::uint64_t{lba + count} * 100 / volume_sectors);
		if (percent >= reported + 25) {
			reported = percent - percent % 25;
			qos::runtime::println("installer: {}% written", reported);
		}
	}
	if (had_gpt && disk_sectors - 1 <= 0xFFFFFFFFu && disk_sectors > volume_sectors) {
		std::vector<char> zero(SECTOR);
		if (!is_done(ata::raw_write(static_cast<ata::Disk>(number), static_cast<std::uint32_t>(disk_sectors - 1), zero),
			"clearing the last sector"sv)) {
			qos::runtime::println("installer: the old backup GPT (the last sector) can't be cleared");
			return false;
		}
	}
	return true;
}

// Whether the disk holds what was written: sector 0 as made, the rest as
// the volume has it
bool is_verified(const std::uint32_t number, const std::uint32_t volume_sectors, const std::vector<char> &sector0)
{
	std::vector<char> expected(CHUNK_SECTORS * SECTOR);
	std::vector<char> found(CHUNK_SECTORS * SECTOR);
	const std::span<char> first{found.data(), SECTOR};
	const auto disk = static_cast<ata::Disk>(number);
	if (!is_done(ata::raw_read(disk, 0, first), "reading back"sv) || !std::ranges::equal(first, sector0)) {
		qos::runtime::println("installer: sector 0 reads back different");
		return false;
	}
	for (std::uint32_t lba = 1; lba < volume_sectors; lba += CHUNK_SECTORS) {
		const auto count = std::min(CHUNK_SECTORS, volume_sectors - lba);
		const std::span<char> want{expected.data(), count * SECTOR};
		const std::span<char> got{found.data(), count * SECTOR};
		if (!fs::root_sectors(lba, want) || !is_done(ata::raw_read(disk, lba, got), "reading back"sv)) {
			qos::runtime::println("installer: sectors {}+{} can't be read back", lba, count);
			return false;
		}
		if (!std::ranges::equal(want, got)) {
			qos::runtime::println("installer: sectors {}+{} read back different", lba, count);
			return false;
		}
	}
	return true;
}

int install(const Options &options)
{
	fs::Root root{};
	if (!fs::root(root) || root.kind != fs::RootKind::QOS_MEMORY) {
		qos::runtime::println("installer: QOS wasn't booted from a disk in memory (the CD): nothing to install from");
		return REFUSED;
	}
	const auto number = target_disk(options);
	if (!number) {
		return REFUSED;
	}
	const auto disk = static_cast<ata::Disk>(*number);
	ata::Table table;
	if (!ata::table(disk, table)) {
		qos::runtime::println("installer: disk {}'s partition table can't be read", *number);
		return REFUSED;
	}
	describe(*number, table);
	if (table.count != 0 && !options.is_erasing) {
		qos::runtime::println("installer: disk {} has partitions: left as it is (--erase to install over them)", *number);
		return REFUSED;
	}
	const auto volume_sectors = root.sectors;
	if (table.disk_sectors < volume_sectors) {
		qos::runtime::println("installer: disk {} is smaller than QOS's volume ({} sectors)", *number, volume_sectors);
		return REFUSED;
	}
	const auto qos_sectors = static_cast<std::uint32_t>(std::min<std::uint64_t>(QOS_REACH, table.disk_sectors) - 1);
	if (!ata::allow_writes(disk) || !remove_cd_programs()) {
		return REFUSED;
	}
	const auto sector0 = boot_sector(*number, qos_sectors);
	if (!sector0) {
		return REFUSED;
	}
	qos::runtime::println("installer: writing QOS ({} sectors) onto disk {}{}", volume_sectors, *number,
		table.count != 0 ? ", over its partitions"sv : ""sv);
	// sector 0 last: a disk left half-written doesn't boot
	if (!write_volume(*number, volume_sectors, table.scheme == ata::Scheme::GPT, table.disk_sectors)
		|| !is_done(ata::raw_flush(disk), "flushing"sv)) {
		qos::runtime::println("installer: failed: disk {} is half written (its old sector 0 is still there)", *number);
		return REFUSED;
	}
	if (!is_done(ata::raw_write(disk, 0, *sector0), "writing sector 0"sv) || !is_done(ata::raw_flush(disk), "flushing"sv)) {
		qos::runtime::println("installer: failed: sector 0 of disk {} can't be written", *number);
		return REFUSED;
	}
	if (!is_verified(*number, volume_sectors, *sector0)) {
		qos::runtime::println("installer: failed: disk {} doesn't hold what was written", *number);
		return REFUSED;
	}
	qos::runtime::println("installer: partition 1 is QOS (sectors 1-{}); no data partition (QOS can't make a FAT volume yet)",
		qos_sectors);
	qos::runtime::println("installer: done, restart to boot QOS from disk {}", *number);
	return INSTALLED;
}

} // namespace installer::detail

int main()
{
	const auto options = installer::detail::parsed_options();
	if (!options) {
		qos::runtime::println("usage: installer [--erase] [--disk N]");
		return installer::detail::WRONG_ARGUMENTS;
	}
	return installer::detail::install(*options);
}
