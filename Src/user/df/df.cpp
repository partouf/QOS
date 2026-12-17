// df: the root's file system and every mount point the program sees (its
// own, then the ones of every program, as data: Docs/PartitionedDisk.md),
// each with its kind, size, used and free room (fs::space), in K, M or G,
// and how full it is; the layers that store nothing (proc, dev) with
// dashes. Counting a FAT volume's free clusters reads its whole FAT.
// Exits with 0, 1 if a volume couldn't be asked.
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace df::detail {

using namespace std::literals;

std::string_view kind_name(const fs::VolumeKind kind)
{
	switch (kind) {
	case fs::VolumeKind::QOS: return "QOS"sv;
	case fs::VolumeKind::FAT16: return "FAT16"sv;
	case fs::VolumeKind::FAT32: return "FAT32"sv;
	case fs::VolumeKind::MEMORY: return "memory"sv;
	case fs::VolumeKind::PROGRAM: return "program"sv;
	case fs::VolumeKind::DEVICES: return "devices"sv;
	case fs::VolumeKind::EMPTY: return "empty"sv;
	}
	return "?"sv;
}

// bytes as "512", "1.5K", "31.9M", "2.0G"
std::string human(const std::uint64_t bytes)
{
	constexpr std::string_view UNITS = "KMGT";
	if (bytes < 1024) {
		return std::to_string(bytes);
	}
	std::uint64_t value = bytes;
	std::size_t unit = 0;
	while (value >= 1024 * 1024 && unit + 1 < UNITS.size()) {
		value /= 1024;
		++unit;
	}
	const auto tenths = value * 10 / 1024;	// in UNITS[unit]
	return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + UNITS[unit];
}

// One line for the volume path is on, shown as name; false if it couldn't be asked
bool print_volume(const std::string_view path, const std::string_view name)
{
	fs::Space space;
	if (!fs::space(path, space)) {
		qos::runtime::println(qos::runtime::stream::err(), "df: {}: can't be asked", name);
		return false;
	}
	if (space.total == 0) {
		qos::runtime::println("{:<12} {:<8} {:>8} {:>8} {:>8} {:>5}", name, kind_name(space.kind), "-", "-", "-", "-");
		return true;
	}
	const auto total = space.total * space.unit;
	const auto free = space.free * space.unit;
	const auto used = total - free;
	qos::runtime::println("{:<12} {:<8} {:>8} {:>8} {:>8} {:>4}%", name, kind_name(space.kind), human(total), human(used),
		human(free), (used * 100 + total - 1) / total);
	return true;
}

} // namespace df::detail

int main()
{
	namespace detail = df::detail;
	qos::runtime::println("{:<12} {:<8} {:>8} {:>8} {:>8} {:>5}", "Mounted on", "Type", "Size", "Used", "Free", "Use%");
	bool all = detail::print_volume("", "/");
	fs::Entry point;
	for (std::uint32_t index = 0; fs::mount_point(index, point); ++index) {
		const std::string_view name{point.name, point.name_length < sizeof(point.name) ? point.name_length : sizeof(point.name)};
		all = detail::print_volume(name, name) && all;
	}
	return all ? 0 : 1;
}
