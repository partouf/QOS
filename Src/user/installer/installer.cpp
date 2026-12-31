// installer --ask: installs QOS, as booted from the CD (the boot disk in
// memory: memdisk, tools/make_survey_disk.sh INSTALL=ask), asking which disk,
// which partitions and file systems with where they are mounted, and the
// first user (asked.h). Everything on the disk goes.
// installer [--erase] [--disk N]: without asking or a keyboard (a server seen
// only through its console; INSTALL=1), QOS alone, no partition for data.
// The disk is the only one the module ata has, or disk N; one with
// partitions is left alone unless --erase.
// The volume in memory is written from sector 0 (boot_volume.h). Only for
// clearances 0-1 (mods/startup runs sbin/setup or sbin/survey with clearance 1
// on the CD): ata::allow_writes, fs::root_sectors and ata's raw sector calls
// work only while QOS runs from a disk in memory.
// Exits with 0 when installed, 1 when refused or failed, 2 for wrong
// arguments.
#include "asked.h"
#include "boot_volume.h"
#include "layout.h"
#include "unneeded_modules.h"

#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace installer::detail {

struct Options {
	bool is_asking = false;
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
		if (*argument == "--ask"sv && arguments.size() == 1) {
			options.is_asking = true;
		} else if (*argument == "--erase"sv) {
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
	if (ata::block_sectors(disk) != 1) {
		qos::runtime::println("installer: disk {} has blocks of more than 512 bytes: QOS can't start from it yet", *number);
		return REFUSED;
	}
	const auto volume_sectors = root.sectors;
	if (table.disk_sectors < volume_sectors) {
		qos::runtime::println("installer: disk {} is smaller than QOS's volume ({} sectors)", *number, volume_sectors);
		return REFUSED;
	}
	if (!ata::allow_writes(disk)) {	// (sector 0 can't be read raw before it either)
		qos::runtime::println("installer: disk {} can't be written: its driver only reads", *number);
		return REFUSED;
	}
	const auto signature = boot_volume::signature_of(*number);
	if (!signature || !boot_volume::remove_cd_programs() || !unneeded_modules::leave_out()) {
		return REFUSED;
	}
	const mbr_sector::Entry qos_entry = layout::qos_partition(table.disk_sectors);
	qos::runtime::println("installer: writing QOS ({} sectors) onto disk {}{}", volume_sectors, *number,
		table.count != 0 ? ", over its partitions"sv : ""sv);
	if (!boot_volume::write(*number, table, volume_sectors, *signature, std::span{&qos_entry, 1})) {
		return REFUSED;
	}
	qos::runtime::println("installer: partition 1 is QOS (sectors 1-{}); no data partition", qos_entry.sectors);
	qos::runtime::println("installer: done, restart to boot QOS from disk {}", *number);
	return INSTALLED;
}

} // namespace installer::detail

int main()
{
	const auto options = installer::detail::parsed_options();
	if (!options) {
		qos::runtime::println("usage: installer --ask | [--erase] [--disk N]");
		return installer::detail::WRONG_ARGUMENTS;
	}
	return options->is_asking ? installer::asked::install() : installer::detail::install(*options);
}
