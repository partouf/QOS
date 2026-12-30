#include "layout.h"

#include <algorithm>
#include <charconv>
#include <limits>

namespace installer::layout::detail {

constexpr std::uint8_t QOS_TYPE = 0x7F;
constexpr std::uint8_t FAT32_TYPE = 0x0C;
constexpr std::uint8_t LINUX_TYPE = 0x83;
constexpr std::uint64_t QOS_REACH = 65536;	// QOS's file system has sector numbers of 16 bits
constexpr std::uint64_t MOST_SECTOR = std::numeric_limits<std::uint32_t>::max();	// fs's reach, and the table's
constexpr std::size_t MOST_MOUNT_NAME = 15;
constexpr std::size_t MOST_USER_NAME = 8;

bool is_lower_or_digit(const char c)
{
	return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

} // namespace installer::layout::detail

namespace installer::layout {

std::string_view name_of(const FileSystem file_system)
{
	return file_system == FileSystem::EXT4 ? "ext4" : "fat32";
}

std::optional<FileSystem> file_system_in(const std::string_view text)
{
	for (const auto file_system : {FileSystem::EXT4, FileSystem::FAT32}) {
		if (text == name_of(file_system)) {
			return file_system;
		}
	}
	return std::nullopt;
}

std::optional<std::uint64_t> sectors_in(const std::string_view text)
{
	if (text == "rest") {
		return 0;
	}
	std::uint64_t number = 0;
	const auto *const end = text.data() + text.size();
	const auto [unit, error] = std::from_chars(text.data(), end, number);
	if (error != std::errc{} || number == 0 || end - unit != 1) {
		return std::nullopt;
	}
	const char letter = *unit;
	const std::uint64_t megabytes = letter == 'M' || letter == 'm' ? 1 : letter == 'G' || letter == 'g' ? 1024
		: letter == 'T' || letter == 't' ? 1024 * 1024 : 0;
	if (megabytes == 0 || number > detail::MOST_SECTOR) {	// (no disk is that big, and the product fits)
		return std::nullopt;
	}
	return number * megabytes * SECTORS_PER_MB;
}

std::string size_text(const std::uint64_t sectors)
{
	if (sectors == 0) {
		return "rest";
	}
	const auto megabytes = sectors / SECTORS_PER_MB;
	return megabytes >= 10 * 1024 ? std::to_string(megabytes / 1024) + "G" : std::to_string(megabytes) + "M";
}

mbr_sector::Entry qos_partition(const std::uint64_t disk_sectors)
{
	return {detail::QOS_TYPE, true, 1, static_cast<std::uint32_t>(std::min(detail::QOS_REACH, disk_sectors) - 1)};
}

std::optional<std::vector<mbr_sector::Entry>> entries_of(const std::span<const Volume> volumes, const std::uint64_t disk_sectors)
{
	if (volumes.size() > MOST_VOLUMES) {
		return std::nullopt;
	}
	const auto disk_end = std::min(disk_sectors, detail::MOST_SECTOR);
	std::vector<mbr_sector::Entry> entries{qos_partition(disk_sectors)};
	auto at = FIRST_FREE;
	for (std::size_t i = 0; i < volumes.size(); ++i) {
		const auto &volume = volumes[i];
		const auto left = at < disk_end ? disk_end - at : 0;
		const auto sectors = volume.sectors != 0 ? volume.sectors : left;
		if (sectors < LEAST_SECTORS || sectors > left || (volume.sectors == 0 && i + 1 != volumes.size())) {
			return std::nullopt;
		}
		entries.push_back({volume.file_system == FileSystem::EXT4 ? detail::LINUX_TYPE : detail::FAT32_TYPE, false,
			static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(sectors)});
		at += sectors;
	}
	return entries;
}

bool is_mount_name(const std::string_view name)
{
	return !name.empty() && name.size() <= detail::MOST_MOUNT_NAME && std::ranges::all_of(name, [](const char c) {
		return detail::is_lower_or_digit(c) || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
	});
}

bool is_user_name(const std::string_view name)
{
	return !name.empty() && name.size() <= detail::MOST_USER_NAME && ((name[0] >= 'a' && name[0] <= 'z') || name[0] == '_')
		&& name != "root" && std::ranges::all_of(name, [](const char c) { return detail::is_lower_or_digit(c) || c == '-' || c == '_'; });
}

} // namespace installer::layout
