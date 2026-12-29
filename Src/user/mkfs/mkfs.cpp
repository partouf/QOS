// mkfs DISK PARTITION [LABEL]: a new, empty FAT32 volume on partition
// PARTITION (its number, as fdisk and bin/partitions show it) of disk DISK,
// through the module ata (ata::write_volume, ata::finish_volume). The
// layout: fat32_format.h. The FATs are cleared in pieces of 1MB, with the
// progress printed; the boot sector is written last. If the partition is
// the boot disk's data partition and none is mounted yet, fs mounts it at
// data as soon as mkfs is done. Refused for the root's partition and a
// mounted one (ata says why). Needs clearance 3 or lower. Exit codes: 0 done,
// 1 no such disk or partition, 2 wrong arguments, 3 refused or failed.
#include "fat32_format.h"

#include "qos/modules/ata.h"
#include "qos/modules/programs.h"
#include "qos/modules/randomness.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace mkfs::detail {

constexpr int DONE = 0;
constexpr int NOT_FOUND = 1;
constexpr int WRONG_ARGUMENTS = 2;
constexpr int FAILED = 3;

constexpr std::uint32_t CHUNK_SECTORS = 2048;	// 1MB a call

std::optional<std::uint32_t> parse_number(const std::string_view text)
{
	if (text.empty() || text.size() > 9) {
		return std::nullopt;
	}
	std::uint32_t value = 0;
	for (const char c : text) {
		if (c < '0' || c > '9') {
			return std::nullopt;
		}
		value = value * 10 + static_cast<std::uint32_t>(c - '0');
	}
	return value;
}

std::optional<ata::Partition> find_partition(const ata::Disk disk, const std::uint32_t number)
{
	ata::Table table;
	if (!ata::table(disk, table)) {
		return std::nullopt;
	}
	for (std::uint32_t index = 0; index < table.count; ++index) {
		ata::Partition partition;
		if (ata::partition(disk, index, partition) && partition.number == number) {
			return partition;
		}
	}
	return std::nullopt;
}

std::string_view reason(const ata::Change change)
{
	switch (change) {
	case ata::Change::READ_ONLY: return "the disk is only read (QOS booted from memory)"sv;
	case ata::Change::HOLDS_ROOT: return "the partition holds the root's file system"sv;
	case ata::Change::MOUNTED: return "the partition is mounted"sv;
	case ata::Change::OUT_OF_BOUNDS: return "past the partition's end"sv;
	case ata::Change::WRITE_FAILED: return "writing the disk failed"sv;
	case ata::Change::NO_SUCH_PARTITION: return "no such partition"sv;
	default: return "refused"sv;
	}
}

// Prints "mkfs: 40%" each time another tenth is written
class Progress {
public:
	explicit Progress(const std::uint64_t total) : total_{total} {}

	void add(const std::uint64_t sectors)
	{
		done_ += sectors;
		const auto tenths = total_ == 0 ? 10 : done_ * 10 / total_;
		if (tenths > printed_ && tenths < 10) {
			printed_ = tenths;
			qos::runtime::println("mkfs: {}%", tenths * 10);
		}
	}

private:
	std::uint64_t total_;
	std::uint64_t done_ = 0;
	std::uint64_t printed_ = 0;
};

// One of fat32_format's writes, in pieces of CHUNK_SECTORS
ata::Change write(const ata::Disk disk, const std::uint32_t number, const fat32_format::Write &write,
	const std::vector<std::byte> &zeros, Progress &progress)
{
	for (std::uint64_t done = 0; done < write.sectors;) {
		const auto count = static_cast<std::uint32_t>(std::min<std::uint64_t>(write.sectors - done, CHUNK_SECTORS));
		const auto data = write.bytes.empty()
			? std::span<const std::byte>{zeros.data(), std::size_t{count} * fat32_format::SECTOR_SIZE}
			: std::as_bytes(std::span{write.bytes}).subspan(done * fat32_format::SECTOR_SIZE,
				std::size_t{count} * fat32_format::SECTOR_SIZE);
		const auto change = ata::write_volume(disk, number, write.first_sector + done, count, data);
		if (change != ata::Change::DONE) {
			return change;
		}
		done += count;
		progress.add(count);
	}
	return ata::Change::DONE;
}

} // namespace mkfs::detail

int main()
{
	namespace detail = mkfs::detail;
	namespace fat32_format = mkfs::fat32_format;
	const auto arguments = qos::runtime::arguments();
	const auto disk_number = detail::parse_number(arguments[0]);
	const auto partition_number = detail::parse_number(arguments[1]);
	const auto label = fat32_format::label_of(arguments[2]);
	if (!disk_number || !partition_number || arguments.size() > 3) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: mkfs DISK PARTITION [LABEL]");
		return detail::WRONG_ARGUMENTS;
	}
	if (!label) {
		qos::runtime::println(qos::runtime::stream::err(),
			"mkfs: a label is at most 11 letters, digits, spaces and !#$%&'()-@^_`{{}}~");
		return detail::WRONG_ARGUMENTS;
	}
	if (qos::runtime::clearance() > programs::CLEARANCE_PRIVILEGED_USERS) {
		qos::runtime::println(qos::runtime::stream::err(), "mkfs: requires clearance {}; this program has clearance {}",
			programs::CLEARANCE_PRIVILEGED_USERS, qos::runtime::clearance());
		return detail::FAILED;
	}
	const auto disk = static_cast<ata::Disk>(*disk_number);
	const auto partition = detail::find_partition(disk, *partition_number);
	if (!partition) {
		qos::runtime::println(qos::runtime::stream::err(), "mkfs: disk {} has no partition {}", *disk_number,
			*partition_number);
		return detail::NOT_FOUND;
	}
	fat32_format::Refusal refusal{};
	const auto layout = fat32_format::plan(partition->sectors, partition->first_sector, refusal);
	if (!layout) {
		qos::runtime::println(qos::runtime::stream::err(), "mkfs: the partition is too {} for FAT32",
			refusal == fat32_format::Refusal::TOO_SMALL ? "small (at least 65525 clusters)"sv : "big (2TB at most)"sv);
		return detail::FAILED;
	}
	std::uint32_t volume_id = 0;
	if (!randomness::fill(std::span{reinterpret_cast<char *>(&volume_id), sizeof(volume_id)})) {
		volume_id = static_cast<std::uint32_t>(partition->first_sector) ^ layout->clusters;
	}
	qos::runtime::println("mkfs: FAT32 on disk {} partition {}: {} clusters of {} bytes, FATs of {} sectors",
		*disk_number, *partition_number, layout->clusters, layout->sectors_per_cluster * fat32_format::SECTOR_SIZE,
		layout->fat_sectors);
	const auto writes = fat32_format::writes(*layout, *label, volume_id);
	std::uint64_t total = 0;
	for (const auto &write : writes) {
		total += write.sectors;
	}
	const std::vector<std::byte> zeros(std::size_t{detail::CHUNK_SECTORS} * fat32_format::SECTOR_SIZE);
	detail::Progress progress{total};
	for (const auto &write : writes) {
		const auto change = detail::write(disk, *partition_number, write, zeros, progress);
		if (change != ata::Change::DONE) {
			qos::runtime::println(qos::runtime::stream::err(), "mkfs: {}", detail::reason(change));
			return change == ata::Change::NO_SUCH_PARTITION ? detail::NOT_FOUND : detail::FAILED;
		}
	}
	const auto finished = ata::finish_volume(disk, *partition_number);
	if (finished != ata::Change::DONE) {
		qos::runtime::println(qos::runtime::stream::err(), "mkfs: {}", detail::reason(finished));
		return detail::FAILED;
	}
	qos::runtime::println("mkfs: done");
	return detail::DONE;
}
