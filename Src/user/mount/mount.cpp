// mount: the volumes mounted on partitions, and the partitions that aren't
// with the words that name them (without arguments), or one more mounted for
// every program, until QOS restarts or, with --save first, at every boot (a
// line in etc/mounts.conf, naming the partition by partition_ids::id_of):
//   mount NAME guid GUID [read-only]
//   mount NAME mbr SIGNATURE NUMBER [read-only]
//   mount NAME disk N partition M [read-only]
//   mount --save NAME                              one that is mounted already
// (fs::mount_volume, qos/modules/fs.h).
// Mounting needs clearance 3 or lower. Exits with 0, 1 if the partition or
// its file system isn't there, 2 for wrong arguments, 3 if refused or not saved.
#include "mounts_file.h"
#include "partition_ids.h"
#include "saving.h"
#include "../fdisk/partition_types.h"

#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <cstdint>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mount::detail {

using namespace std::literals;

constexpr int NOT_FOUND = 1;
constexpr int WRONG_ARGUMENTS = 2;
constexpr int REFUSED = 3;

std::string_view origin_name(const fs::VolumeOrigin origin)
{
	switch (origin) {
	case fs::VolumeOrigin::CONFIG: return "mounts.conf"sv;
	case fs::VolumeOrigin::COMMAND: return "mount"sv;
	}
	return "?"sv;
}

std::string_view kind_name(const fs::VolumeKind kind)
{
	switch (kind) {
	case fs::VolumeKind::FAT16: return "FAT16"sv;
	case fs::VolumeKind::FAT32: return "FAT32"sv;
	case fs::VolumeKind::EXT4: return "ext4"sv;
	default: return "?"sv;
	}
}

std::string_view why(const fs::MountResult result)
{
	switch (result) {
	case fs::MountResult::DONE: return "mounted"sv;
	case fs::MountResult::BAD_LINE: return "a name is 1 to 15 letters, digits, '-' and '_', then the partition"sv;
	case fs::MountResult::NAME_TAKEN: return "the name is taken"sv;
	case fs::MountResult::NO_SUCH_PARTITION: return "no such partition"sv;
	case fs::MountResult::AMBIGUOUS: return "several disks have that signature"sv;
	case fs::MountResult::BEYOND_REACH: return "it ends past sector 2^32 - 1, beyond fs's reach"sv;
	case fs::MountResult::HOLDS_ROOT: return "it holds the root's file system"sv;
	case fs::MountResult::ALREADY_MOUNTED: return "it is mounted already"sv;
	case fs::MountResult::NO_FILE_SYSTEM: return "no FAT16, FAT32 or ext4 volume on it"sv;
	case fs::MountResult::NOT_MOUNTED: return "nothing is mounted there"sv;
	case fs::MountResult::STAYS: return "it can't be unmounted"sv;
	case fs::MountResult::NO_MEMORY: return "no memory for it"sv;
	case fs::MountResult::NOT_SUPPORTED: return "an ext2, ext3 or ext4 volume with features fs doesn't know"sv;
	case fs::MountResult::NEEDS_RECOVERY: return "an ext4 volume that was cut off: its journal must be replayed first (not done read-only, nor with a damaged or unknown one)"sv;
	case fs::MountResult::DAMAGED: return "a damaged ext4 volume"sv;
	}
	return "?"sv;
}

std::string type_name(const ata::Table &table, const ata::Partition &partition)
{
	if (table.scheme == ata::Scheme::GPT) {
		return partition.name_length != 0 ? fmt::format("\"{}\"", std::string_view{partition.name, partition.name_length})
			: std::string{fdisk::partition_types::gpt_name(partition.type_guid)};
	}
	const auto name = fdisk::partition_types::mbr_name(partition.mbr_type);
	return name.empty() ? fmt::format("type 0x{:02X}", partition.mbr_type) : std::string{name};
}

bool overlaps(const ata::Partition &partition, const std::uint64_t first_sector, const std::uint64_t sectors)
{
	return partition.first_sector < first_sector + sectors && first_sector < partition.first_sector + partition.sectors;
}

// Mounted, or with the root's file system on it
bool is_in_use(const std::uint32_t disk, const ata::Partition &partition)
{
	fs::Root root;
	if (fs::root(root) && root.kind != fs::RootKind::QOS_MEMORY && root.disk == disk
		&& overlaps(partition, root.first_sector, root.sectors)) {
		return true;
	}
	fs::MountedVolume volume;
	for (std::uint32_t index = 0; fs::mounted_volume(index, volume, {}, {}); ++index) {
		if (volume.disk == disk && overlaps(partition, volume.first_sector, volume.sectors)) {
			return true;
		}
	}
	return false;
}

void list_unmounted()
{
	bool is_first = true;
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		const auto disk = static_cast<ata::Disk>(number);
		ata::Table table;
		ata::Partition partition;
		if (!ata::table(disk, table)) {
			continue;
		}
		for (std::uint32_t index = 0; ata::partition(disk, index, partition); ++index) {
			if (is_in_use(number, partition)) {
				continue;
			}
			if (is_first) {
				qos::runtime::println("\nnot mounted (mount [--save] NAME PARTITION, --save: at every boot):");
				is_first = false;
			}
			qos::runtime::println("{:<22} {:>4} {:>4} {:>12} {:>8}  {:<11} {}", type_name(table, partition), number,
				partition.number, partition.first_sector, partition.sectors / 2048, "", partition_ids::id_of(disk, table, partition));
		}
	}
}

int list()
{
	qos::runtime::println("{:<15} {:<6} {:>4} {:>4} {:>12} {:>8}  {:<11} {}", "name", "kind", "disk", "part", "first", "MB",
		"how", "partition");
	fs::MountedVolume volume;
	for (std::uint32_t index = 0; fs::mounted_volume(index, volume, {}, {}); ++index) {
		std::string name(volume.name_length, '\0');
		std::string id(volume.id_length, '\0');
		if (!fs::mounted_volume(index, volume, name, id)) {
			break;	// unmounted meanwhile
		}
		name.resize(volume.name_length);
		id.resize(volume.id_length);
		qos::runtime::println("{:<15} {:<6} {:>4} {:>4} {:>12} {:>8}  {:<11} {}{}", name,
			kind_name(volume.kind), volume.disk, volume.partition, volume.first_sector,
			volume.sectors / 2048, origin_name(volume.origin), id,
			(volume.flags & fs::VOLUME_READ_ONLY) != 0 ? " read-only"sv : ""sv);
	}
	list_unmounted();
	return 0;
}

void print_usage()
{
	qos::runtime::println(qos::runtime::stream::err(),
		"usage: mount                                          what is mounted, and what could be\n"
		"       mount [--save] NAME PARTITION [read-only]      --save: at every boot (etc/mounts.conf)\n"
		"       mount --save NAME                              one that is mounted already\n"
		"PARTITION, as mount shows it for each:\n"
		"       mbr SIGNATURE NUMBER     the number its disk was given when it was partitioned\n"
		"       guid GUID                the partition's own (a disk with a GPT)\n"
		"       disk N partition M       changes when the disk is attached elsewhere");
}

std::optional<fs::MountedVolume> mounted_at(const std::string_view name)
{
	fs::MountedVolume volume;
	std::string found(name.size(), '\0');
	for (std::uint32_t index = 0; fs::mounted_volume(index, volume, found, {}); ++index) {
		if (volume.name_length == name.size() && found == name) {
			return volume;
		}
	}
	return std::nullopt;
}

// The words that name volume's partition in etc/mounts.conf
std::optional<std::string> saved_id(const fs::MountedVolume &volume)
{
	const auto disk = static_cast<ata::Disk>(volume.disk);
	ata::Table table;
	ata::Partition partition;
	if (!ata::table(disk, table)) {
		return std::nullopt;
	}
	for (std::uint32_t index = 0; ata::partition(disk, index, partition); ++index) {
		if (partition.number == volume.partition) {
			return partition_ids::id_of(disk, table, partition);
		}
	}
	return std::nullopt;
}

int save(const std::string_view name, const bool is_read_only)
{
	const auto volume = mounted_at(name);
	if (!volume) {
		qos::runtime::println(qos::runtime::stream::err(), "mount: nothing is mounted at {}", name);
		return NOT_FOUND;
	}
	auto id = saved_id(*volume);
	const auto text = saving::mounts();
	if (id && is_read_only) {
		*id += " read-only";
	}
	if (!id || !text || !saving::replace_mounts(mounts_file::with(*text, name, *id))) {
		qos::runtime::println(qos::runtime::stream::err(), "mount: {}: mounted, but not saved: /{} can't be changed", name,
			fs::MOUNTS_FILE);
		return REFUSED;
	}
	qos::runtime::println("/{}: {} {}", fs::MOUNTS_FILE, name, *id);
	return 0;
}

} // namespace mount::detail

int main()
{
	namespace detail = mount::detail;
	const auto given = qos::runtime::arguments();
	std::vector<std::string_view> arguments(given.begin(), given.end());
	if (arguments.empty()) {
		return detail::list();
	}
	const bool is_saving = arguments[0] == "--save";
	if (is_saving) {
		arguments.erase(arguments.begin());
	}
	const bool is_mounted_already = is_saving && arguments.size() == 1;
	if (arguments.size() < 3 && !is_mounted_already) {
		detail::print_usage();
		return detail::WRONG_ARGUMENTS;
	}
	if (qos::runtime::clearance() > programs::CLEARANCE_PRIVILEGED_USERS) {
		qos::runtime::println(qos::runtime::stream::err(), "mount: mounting requires clearance {}; this program has clearance {}",
			programs::CLEARANCE_PRIVILEGED_USERS, qos::runtime::clearance());
		return detail::REFUSED;
	}
	if (is_mounted_already) {
		const auto volume = detail::mounted_at(arguments[0]);
		return detail::save(arguments[0], volume && (volume->flags & fs::VOLUME_READ_ONLY) != 0);
	}
	std::string partition;
	for (std::uint32_t i = 1; i < arguments.size(); ++i) {
		if (i != 1) {
			partition += ' ';
		}
		partition += arguments[i];
	}
	const auto result = fs::mount_volume(arguments[0], partition);
	if (result == fs::MountResult::DONE) {
		return is_saving ? detail::save(arguments[0], arguments.back() == "read-only") : 0;
	}
	qos::runtime::println(qos::runtime::stream::err(), "mount: {}: {}", arguments[0], detail::why(result));
	if (is_saving && result == fs::MountResult::NAME_TAKEN && detail::mounted_at(arguments[0])) {
		qos::runtime::println(qos::runtime::stream::err(), "mount: \"mount --save {}\" saves what is mounted there", arguments[0]);
	}
	if (result == fs::MountResult::BAD_LINE) {
		detail::print_usage();
		return detail::WRONG_ARGUMENTS;
	}
	return result == fs::MountResult::NO_SUCH_PARTITION || result == fs::MountResult::NO_FILE_SYSTEM ? detail::NOT_FOUND
		: detail::REFUSED;
}
