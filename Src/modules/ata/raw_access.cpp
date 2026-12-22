// Raw sectors for an installer (raw_access.h)
#include "raw_access.h"

#include "disks.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace ata::raw_access::detail {

constexpr std::uint32_t SECTOR_SIZE = 512;

// Why disk can't be had raw; DONE if it can
RawResult refusal(const Disk disk)
{
	if (disks::sectors(disk) == 0) {
		return RawResult::NO_DISK;
	}
	if (!disks::is_booted_from_memory()) {
		return RawResult::NOT_FROM_MEMORY;
	}
	return disks::is_writable(disk) ? RawResult::DONE : RawResult::NOT_ALLOWED;
}

// How many whole sectors size bytes are, if it is a whole number of them
// (at least one) lying within disk from lba on; 0 if not
std::uint32_t sector_count(const Disk disk, const std::uint64_t lba, const std::size_t size)
{
	if (size == 0 || size % SECTOR_SIZE != 0 || size / SECTOR_SIZE > 0xFFFFFFFFu) {
		return 0;
	}
	const auto count = static_cast<std::uint32_t>(size / SECTOR_SIZE);
	const auto disk_sectors = disks::sectors(disk);
	return lba < disk_sectors && count <= disk_sectors - lba ? count : 0;
}

RawResult done_if(const bool is_done)
{
	return is_done ? RawResult::DONE : RawResult::FAILED;
}

} // namespace ata::raw_access::detail

namespace ata::raw_access {

RawResult read(const Disk disk, const std::uint64_t lba, const std::span<std::byte> out)
{
	if (const auto refused = detail::refusal(disk); refused != RawResult::DONE) {
		return refused;
	}
	const auto count = detail::sector_count(disk, lba, out.size());
	if (count == 0) {
		return RawResult::BAD_REQUEST;
	}
	return detail::done_if(disks::read(disk, lba, count, out));
}

RawResult write(const Disk disk, const std::uint64_t lba, const std::span<const std::byte> data)
{
	if (const auto refused = detail::refusal(disk); refused != RawResult::DONE) {
		return refused;
	}
	const auto count = detail::sector_count(disk, lba, data.size());
	if (count == 0) {
		return RawResult::BAD_REQUEST;
	}
	if (lba != 0) {
		return detail::done_if(disks::write(disk, lba, count, data));
	}
	// the boot sector last: a disk left half written doesn't boot
	if (count > 1 && !disks::write(disk, 1, count - 1, data.subspan(detail::SECTOR_SIZE))) {
		return RawResult::FAILED;
	}
	return detail::done_if(disks::write_boot(disk, data.first(detail::SECTOR_SIZE)));
}

RawResult flush(const Disk disk)
{
	if (const auto refused = detail::refusal(disk); refused != RawResult::DONE) {
		return refused;
	}
	return detail::done_if(disks::flush(disk));
}

} // namespace ata::raw_access
