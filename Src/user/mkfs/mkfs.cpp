// mkfs [-t fat32|ext4] DISK PARTITION [LABEL]: a new, empty volume (FAT32
// unless -t says ext4) on partition PARTITION (its number, as fdisk and
// bin/partitions show it) of disk DISK, through the module ata
// (ata::write_volume, ata::finish_volume). The layouts: fat32_format.h,
// ext4_format.h; the block that makes it a volume is written last. The
// progress is printed. It isn't mounted: sbin/mount, etc/mounts.conf. Refused
// for the root's partition and a mounted one (ata says why). Needs clearance
// 3 or lower. Exit codes: 0 done, 1 no such disk or partition, 2 wrong
// arguments, 3 refused or failed.
#include "ext4_format.h"
#include "fat32_format.h"

#include "qos/modules/ata.h"
#include "qos/modules/programs.h"
#include "qos/modules/randomness.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>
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
	case ata::Change::READ_ONLY: return "the disk is only read (its driver can't write, or QOS booted from memory)"sv;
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

// sectors from first_sector of the partition on: data, or zeros if it is
// empty, in pieces of CHUNK_SECTORS
ata::Change write(const ata::Disk disk, const std::uint32_t number, const std::uint64_t first_sector, const std::uint64_t sectors,
	const std::span<const std::byte> data, Progress &progress)
{
	constexpr std::size_t SECTOR_SIZE = 512;
	static const std::vector<std::byte> zeros(CHUNK_SECTORS * SECTOR_SIZE);
	for (std::uint64_t done = 0; done < sectors;) {
		const auto count = static_cast<std::uint32_t>(std::min<std::uint64_t>(sectors - done, CHUNK_SECTORS));
		const auto piece = data.empty() ? std::span{zeros}.first(count * SECTOR_SIZE) : data.subspan(done * SECTOR_SIZE, count * SECTOR_SIZE);
		const auto change = ata::write_volume(disk, number, first_sector + done, count, piece);
		if (change != ata::Change::DONE) {
			return change;
		}
		done += count;
		progress.add(count);
	}
	return ata::Change::DONE;
}

struct Target {
	ata::Disk disk;
	ata::Partition partition;
	std::string_view label;
};

int say(const std::string_view what)
{
	qos::runtime::println(qos::runtime::stream::err(), "mkfs: {}", what);
	return FAILED;
}

int say(const ata::Change change)
{
	static_cast<void>(say(reason(change)));
	return change == ata::Change::NO_SUCH_PARTITION ? NOT_FOUND : FAILED;
}

int finish(const Target &target)
{
	const auto finished = ata::finish_volume(target.disk, target.partition.number);
	if (finished != ata::Change::DONE) {
		return say(finished);
	}
	qos::runtime::println("mkfs: done");
	return DONE;
}

int make_fat32(const Target &target)
{
	const auto label = fat32_format::label_of(target.label);
	if (!label) {
		static_cast<void>(say("a label is at most 11 letters, digits, spaces and !#$%&'()-@^_`{}~"));
		return WRONG_ARGUMENTS;
	}
	fat32_format::Refusal refusal{};
	const auto layout = fat32_format::plan(target.partition.sectors, target.partition.first_sector, refusal);
	if (!layout) {
		return say(refusal == fat32_format::Refusal::TOO_SMALL ? "the partition is too small (at least 65525 clusters) for FAT32"
			: "the partition is too big (2TB at most) for FAT32");
	}
	std::uint32_t volume_id = 0;
	if (!randomness::fill(std::span{reinterpret_cast<char *>(&volume_id), sizeof(volume_id)})) {
		volume_id = static_cast<std::uint32_t>(target.partition.first_sector) ^ layout->clusters;
	}
	qos::runtime::println("mkfs: FAT32 on disk {} partition {}: {} clusters of {} bytes, FATs of {} sectors",
		static_cast<std::uint32_t>(target.disk), target.partition.number, layout->clusters,
		layout->sectors_per_cluster * fat32_format::SECTOR_SIZE, layout->fat_sectors);
	const auto writes = fat32_format::writes(*layout, *label, volume_id);
	std::uint64_t total = 0;
	for (const auto &write : writes) {
		total += write.sectors;
	}
	Progress progress{total};
	for (const auto &write : writes) {
		const auto change = detail::write(target.disk, target.partition.number, write.first_sector, write.sectors,
			std::as_bytes(std::span{write.bytes}), progress);
		if (change != ata::Change::DONE) {
			return say(change);
		}
	}
	return finish(target);
}

// How much an ext4 volume writes
class Counter final : public ext4_format::Output {
public:
	bool write(std::uint64_t, const std::span<const std::byte> blocks) override
	{
		sectors += blocks.size() / ext4_format::SECTOR_SIZE;
		return true;
	}
	bool clear(std::uint64_t, const std::uint32_t count) override
	{
		sectors += std::uint64_t{count} * ext4_format::SECTORS_PER_BLOCK;
		return true;
	}

	std::uint64_t sectors = 0;
};

class PartitionOutput final : public ext4_format::Output {
public:
	PartitionOutput(const Target &target, const std::uint64_t sectors) : target_{target}, progress_{sectors} {}

	bool write(const std::uint64_t block, const std::span<const std::byte> blocks) override
	{
		return put(block, blocks.size() / ext4_format::SECTOR_SIZE, blocks);
	}
	bool clear(const std::uint64_t block, const std::uint32_t count) override
	{
		return put(block, std::uint64_t{count} * ext4_format::SECTORS_PER_BLOCK, {});
	}

	ata::Change change = ata::Change::DONE;	// why the last one failed

private:
	bool put(const std::uint64_t block, const std::uint64_t sectors, const std::span<const std::byte> data)
	{
		change = detail::write(target_.disk, target_.partition.number, block * ext4_format::SECTORS_PER_BLOCK, sectors, data, progress_);
		return change == ata::Change::DONE;
	}

	const Target &target_;
	Progress progress_;
};

int make_ext4(const Target &target)
{
	if (target.label.size() > ext4_format::MOST_LABEL) {
		static_cast<void>(say("a label is at most 16 bytes"));
		return WRONG_ARGUMENTS;
	}
	ext4_format::Refusal refusal{};
	const auto layout = ext4_format::plan(target.partition.sectors, refusal);
	if (!layout) {
		return say(refusal == ext4_format::Refusal::TOO_SMALL ? "the partition is too small (at least 16MB) for ext4"
			: "the partition is too big (2TB at most) for ext4");
	}
	std::array<std::uint8_t, 32> random{};
	if (!randomness::fill(std::span{reinterpret_cast<char *>(random.data()), random.size()})) {
		return say("no random numbers for the volume's UUID");
	}
	ext4_format::Identity identity{};
	identity.label = target.label;
	std::copy_n(random.begin(), identity.uuid.size(), identity.uuid.begin());
	std::copy_n(random.begin() + identity.uuid.size(), identity.hash_seed.size(), identity.hash_seed.begin());
	identity.uuid[6] = static_cast<std::uint8_t>((identity.uuid[6] & 0x0F) | 0x40);	// RFC 9562: random
	identity.uuid[8] = static_cast<std::uint8_t>((identity.uuid[8] & 0x3F) | 0x80);
	identity.now = static_cast<std::uint32_t>(std::time(nullptr));
	qos::runtime::println("mkfs: ext4 on disk {} partition {}: {} blocks of {} bytes, a journal of {}MB",
		static_cast<std::uint32_t>(target.disk), target.partition.number, layout->blocks, ext4_format::BLOCK_SIZE,
		layout->journal_blocks / (1024 * 1024 / ext4_format::BLOCK_SIZE));
	Counter counter;
	static_cast<void>(ext4_format::make(*layout, identity, counter));
	PartitionOutput output{target, counter.sectors};
	return ext4_format::make(*layout, identity, output) ? finish(target) : say(output.change);
}

} // namespace mkfs::detail

int main()
{
	namespace detail = mkfs::detail;
	const auto arguments = qos::runtime::arguments();
	const std::uint32_t first = arguments[0] == "-t"sv ? 2 : 0;
	const auto kind = first == 0 ? "fat32"sv : arguments[1];
	const auto disk_number = detail::parse_number(arguments[first]);
	const auto partition_number = detail::parse_number(arguments[first + 1]);
	if (!disk_number || !partition_number || arguments.size() > first + 3 || (kind != "fat32"sv && kind != "ext4"sv)) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: mkfs [-t fat32|ext4] DISK PARTITION [LABEL]");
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
	const detail::Target target{disk, *partition, arguments[first + 2]};
	return kind == "ext4"sv ? detail::make_ext4(target) : detail::make_fat32(target);
}
