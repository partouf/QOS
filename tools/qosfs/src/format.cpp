#include "format.h"

#include "error.h"

#include <algorithm>
#include <format>

namespace qosfs::format::detail {

// Field offsets within a record
constexpr std::size_t DIR_TABLE_SECTOR = 14;
constexpr std::size_t DIR_OPTIONS = 16;
constexpr std::size_t VDIR_RESERVED = 1;
constexpr std::size_t TABLE_EXTENDED = 1;
constexpr std::size_t TABLE_NEXT_SECTOR = 2;
constexpr std::size_t TABLE_RESERVED = 4;
constexpr std::size_t FILE_ATTRIBUTES = 12;
constexpr std::size_t FILE_SECTOR = 13;
constexpr std::size_t FILE_CLEARANCE = 15;
constexpr std::size_t FILE_SIZE = 16;

std::uint16_t get16(std::span<const unsigned char> bytes, std::size_t at)
{
	return static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8));
}

void put16(std::span<unsigned char> bytes, std::size_t at, std::uint16_t value)
{
	bytes[at] = static_cast<unsigned char>(value & 0xFF);
	bytes[at + 1] = static_cast<unsigned char>(value >> 8);
}

std::uint32_t get32(std::span<const unsigned char> bytes, std::size_t at)
{
	return get16(bytes, at) | (std::uint32_t{get16(bytes, at + 2)} << 16);
}

void put32(std::span<unsigned char> bytes, std::size_t at, std::uint32_t value)
{
	put16(bytes, at, static_cast<std::uint16_t>(value & 0xFFFF));
	put16(bytes, at + 2, static_cast<std::uint16_t>(value >> 16));
}

std::string get_name(std::span<const unsigned char> field)
{
	const auto end = std::ranges::find(field, 0);
	return std::string(field.begin(), end);
}

void put_name(std::span<unsigned char> field, std::string_view name)
{
	std::ranges::fill(field, 0);
	std::ranges::copy(name.substr(0, field.size()), field.begin());
}

std::span<const unsigned char> record(std::span<const unsigned char> sector, std::size_t index)
{
	return sector.subspan(HEADER_SIZE + index * RECORD_SIZE, RECORD_SIZE);
}

std::span<unsigned char> record(std::span<unsigned char> sector, std::size_t index)
{
	return sector.subspan(HEADER_SIZE + index * RECORD_SIZE, RECORD_SIZE);
}

void check_sector(std::size_t size)
{
	if (size != SECTOR_SIZE) {
		throw Error(std::format("a table is {} bytes, not {}", size, SECTOR_SIZE));
	}
}

} // namespace qosfs::format::detail

using namespace qosfs::format::detail;

namespace qosfs {

std::optional<std::size_t> FileTable::find(std::string_view name) const
{
	const auto found = std::ranges::find(files, name, &FileEntry::name);
	if (found == files.end()) {
		return std::nullopt;
	}
	return static_cast<std::size_t>(found - files.begin());
}

std::optional<std::size_t> Vdir::find(std::string_view name) const
{
	const auto found = std::ranges::find(directories, name, &DirEntry::name);
	if (found == directories.end()) {
		return std::nullopt;
	}
	return static_cast<std::size_t>(found - directories.begin());
}

std::uint8_t table_count(std::span<const unsigned char> sector)
{
	check_sector(sector.size());
	return sector[0];
}

Vdir decode_vdir(std::span<const unsigned char> sector)
{
	const std::uint8_t count = table_count(sector);
	if (count > MAX_DIRECTORIES) {
		throw Error(std::format("VDIR table: {} directories, at most {}", count, MAX_DIRECTORIES));
	}
	Vdir vdir;
	std::ranges::copy(sector.subspan(VDIR_RESERVED, VDIR_RESERVED_SIZE), vdir.reserved.begin());
	for (std::size_t index = 0; index < count; ++index) {
		const auto bytes = record(sector, index);
		DirEntry entry;
		entry.name = get_name(bytes.first(DIR_NAME_LENGTH));
		entry.table_sector = get16(bytes, DIR_TABLE_SECTOR);
		std::ranges::copy(bytes.subspan(DIR_OPTIONS, entry.options.size()), entry.options.begin());
		vdir.directories.push_back(std::move(entry));
	}
	return vdir;
}

FileTable decode_file_table(std::uint16_t number, std::span<const unsigned char> sector)
{
	const std::uint8_t count = table_count(sector);
	if (count > MAX_FILES) {
		throw Error(std::format("file table in sector {}: {} files, at most {}", number, count, MAX_FILES));
	}
	FileTable table;
	table.sector = number;
	if (sector[TABLE_EXTENDED] == 1) {
		table.next = get16(sector, TABLE_NEXT_SECTOR);
	}
	std::ranges::copy(sector.subspan(TABLE_RESERVED, FILE_TABLE_RESERVED_SIZE), table.reserved.begin());
	for (std::size_t index = 0; index < count; ++index) {
		const auto bytes = record(sector, index);
		FileEntry entry;
		entry.name = get_name(bytes.first(NAME_LENGTH));
		entry.attributes = bytes[FILE_ATTRIBUTES];
		entry.sector = get16(bytes, FILE_SECTOR);
		entry.clearance = bytes[FILE_CLEARANCE];
		entry.size = get32(bytes, FILE_SIZE);
		table.files.push_back(std::move(entry));
	}
	return table;
}

void encode_vdir(const Vdir &vdir, std::span<unsigned char> sector)
{
	check_sector(sector.size());
	if (vdir.directories.size() > MAX_DIRECTORIES) {
		throw Error(std::format("VDIR table: {} directories, at most {}", vdir.directories.size(), MAX_DIRECTORIES));
	}
	std::ranges::fill(sector, 0);
	sector[0] = static_cast<unsigned char>(vdir.directories.size());
	std::ranges::copy(vdir.reserved, sector.begin() + VDIR_RESERVED);
	for (std::size_t index = 0; index < vdir.directories.size(); ++index) {
		const auto bytes = record(sector, index);
		const DirEntry &entry = vdir.directories[index];
		put_name(bytes.first(DIR_NAME_LENGTH), entry.name);
		put16(bytes, DIR_TABLE_SECTOR, entry.table_sector);
		std::ranges::copy(entry.options, bytes.begin() + DIR_OPTIONS);
	}
}

void encode_file_table(const FileTable &table, std::span<unsigned char> sector)
{
	check_sector(sector.size());
	if (table.files.size() > MAX_FILES) {
		throw Error(std::format("file table in sector {}: {} files, at most {}", table.sector, table.files.size(),
			MAX_FILES));
	}
	std::ranges::fill(sector, 0);
	sector[0] = static_cast<unsigned char>(table.files.size());
	if (table.next) {
		sector[TABLE_EXTENDED] = 1;
		put16(sector, TABLE_NEXT_SECTOR, *table.next);
	}
	std::ranges::copy(table.reserved, sector.begin() + TABLE_RESERVED);
	for (std::size_t index = 0; index < table.files.size(); ++index) {
		const auto bytes = record(sector, index);
		const FileEntry &entry = table.files[index];
		put_name(bytes.first(NAME_LENGTH), entry.name);
		bytes[FILE_ATTRIBUTES] = entry.attributes;
		put16(bytes, FILE_SECTOR, entry.sector);
		bytes[FILE_CLEARANCE] = entry.clearance;
		put32(bytes, FILE_SIZE, entry.size);
	}
}

std::uint32_t sectors_for(std::uint32_t bytes)
{
	return (bytes + SECTOR_SIZE - 1) / SECTOR_SIZE;
}

} // namespace qosfs
