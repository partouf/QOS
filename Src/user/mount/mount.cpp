// mount: the volumes mounted on partitions (without arguments), or one
// more mounted for every program until QOS restarts:
//   mount NAME guid GUID [read-only]
//   mount NAME mbr SIGNATURE NUMBER [read-only]
//   mount NAME disk N partition M [read-only]
// (fs::mount_volume, qos/modules/fs.h; etc/mounts.conf mounts at boot).
// Mounting needs clearance 3 or lower. Exits with 0, 1 if the partition or
// its file system isn't there, 2 for wrong arguments, 3 if refused.
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace mount::detail {

using namespace std::literals;

constexpr int NOT_FOUND = 1;
constexpr int WRONG_ARGUMENTS = 2;
constexpr int REFUSED = 3;

std::string_view origin_name(const fs::VolumeOrigin origin)
{
	switch (origin) {
	case fs::VolumeOrigin::DATA: return "found"sv;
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
	case fs::MountResult::NEEDS_RECOVERY: return "an ext4 volume that wasn't unmounted: its journal must be replayed first"sv;
	case fs::MountResult::DAMAGED: return "a damaged ext4 volume"sv;
	}
	return "?"sv;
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
	return 0;
}

void print_usage()
{
	qos::runtime::println(qos::runtime::stream::err(),
		"usage: mount [NAME guid GUID | NAME mbr SIGNATURE NUMBER | NAME disk N partition M] [read-only]");
}

} // namespace mount::detail

int main()
{
	namespace detail = mount::detail;
	const auto arguments = qos::runtime::arguments();
	if (arguments.empty()) {
		return detail::list();
	}
	if (arguments.size() < 3) {
		detail::print_usage();
		return detail::WRONG_ARGUMENTS;
	}
	if (qos::runtime::clearance() > programs::CLEARANCE_PRIVILEGED_USERS) {
		qos::runtime::println(qos::runtime::stream::err(), "mount: mounting requires clearance {}; this program has clearance {}",
			programs::CLEARANCE_PRIVILEGED_USERS, qos::runtime::clearance());
		return detail::REFUSED;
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
		return 0;
	}
	qos::runtime::println(qos::runtime::stream::err(), "mount: {}: {}", arguments[0], detail::why(result));
	if (result == fs::MountResult::BAD_LINE) {
		detail::print_usage();
		return detail::WRONG_ARGUMENTS;
	}
	return result == fs::MountResult::NO_SUCH_PARTITION || result == fs::MountResult::NO_FILE_SYSTEM ? detail::NOT_FOUND
		: detail::REFUSED;
}
