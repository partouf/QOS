// QOS's volume in memory onto a disk (boot_volume.h)
#include "boot_volume.h"

#include "qos/modules/fs.h"
#include "qos/runtime/print.h"

#include <algorithm>
#include <cstddef>
#include <vector>

using namespace std::literals;

namespace installer::boot_volume::detail {

constexpr std::uint32_t SECTOR = mbr_sector::SIZE;
constexpr std::uint32_t CHUNK_SECTORS = 128;	// written and compared 64KB at a time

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

// Whether the disk holds the volume's sectors 1 and up
bool is_verified(const std::uint32_t number, const std::uint32_t volume_sectors)
{
	std::vector<char> expected(CHUNK_SECTORS * SECTOR);
	std::vector<char> found(CHUNK_SECTORS * SECTOR);
	const auto disk = static_cast<ata::Disk>(number);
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

bool write_sector_0(const std::uint32_t number, const std::vector<char> &sector)
{
	const auto disk = static_cast<ata::Disk>(number);
	std::vector<char> found(SECTOR);
	if (!is_done(ata::raw_write(disk, 0, sector), "writing sector 0"sv) || !is_done(ata::raw_flush(disk), "flushing"sv)
		|| !is_done(ata::raw_read(disk, 0, found), "reading back"sv)) {
		return false;
	}
	if (found != sector) {
		qos::runtime::println("installer: sector 0 reads back different");
		return false;
	}
	return true;
}

} // namespace installer::boot_volume::detail

namespace installer::boot_volume {

// What the installed QOS must not run at every boot (startup runs
// sbin/survey when it is there)
bool remove_cd_programs()
{
	for (const auto path : {"sbin/setup"sv, "sbin/survey"sv, "sbin/installer"sv}) {
		fs::Entry entry{};
		if (fs::status(path, entry) && !fs::remove(path)) {
			qos::runtime::println("installer: {} can't be removed from the volume in memory", path);
			return false;
		}
	}
	return true;
}

std::optional<std::uint32_t> signature_of(const std::uint32_t number)
{
	std::vector<char> sector(detail::SECTOR);
	if (!detail::is_done(ata::raw_read(static_cast<ata::Disk>(number), 0, sector), "reading sector 0"sv)) {
		return std::nullopt;
	}
	return mbr_sector::signature_of(std::span<const char, mbr_sector::SIZE>{sector});
}

bool write_table(const std::uint32_t number, const ata::Table &old, const std::uint32_t signature,
	const std::span<const mbr_sector::Entry> entries)
{
	const auto disk = static_cast<ata::Disk>(number);
	const std::vector<char> zeros(detail::SECTOR);
	std::vector<char> sector(detail::SECTOR);
	mbr_sector::put_table(std::span<char, mbr_sector::SIZE>{sector}, signature, entries);
	if (old.scheme == ata::Scheme::GPT && old.disk_sectors - 1 <= 0xFFFFFFFFu
		&& (!detail::is_done(ata::raw_write(disk, 1, zeros), "clearing the old GPT"sv)
			|| !detail::is_done(ata::raw_write(disk, static_cast<std::uint32_t>(old.disk_sectors - 1), zeros), "clearing the old GPT's copy"sv))) {
		return false;
	}
	return detail::write_sector_0(number, sector);
}

bool write(const std::uint32_t number, const ata::Table &old, const std::uint32_t volume_sectors, const std::uint32_t signature,
	const std::span<const mbr_sector::Entry> entries)
{
	std::vector<char> sector0(detail::SECTOR);
	if (!fs::root_sectors(0, sector0) || !mbr_sector::is_boot_sector(std::span<const char, mbr_sector::SIZE>{sector0})) {
		qos::runtime::println("installer: the volume in memory has no boot sector");
		return false;
	}
	mbr_sector::put_table(std::span<char, mbr_sector::SIZE>{sector0}, signature, entries);
	// sector 0 last, after comparing the rest: a disk with a wrong or half volume doesn't boot
	if (!detail::write_volume(number, volume_sectors, old.scheme == ata::Scheme::GPT, old.disk_sectors)
		|| !detail::is_done(ata::raw_flush(static_cast<ata::Disk>(number)), "flushing"sv) || !detail::is_verified(number, volume_sectors)) {
		qos::runtime::println("installer: failed: disk {} doesn't hold QOS (its old sector 0 is still there)", number);
		return false;
	}
	return detail::write_sector_0(number, sector0);
}

} // namespace installer::boot_volume
