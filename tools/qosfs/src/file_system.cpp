#include "file_system.h"

#include "error.h"

#include <algorithm>
#include <format>

namespace qosfs {

Vdir FileSystem::read_vdir() const
{
	return decode_vdir(image_.sector(SECTOR_VDIR));
}

void FileSystem::write_vdir(const Vdir &vdir)
{
	encode_vdir(vdir, image_.writable_sector(SECTOR_VDIR));
}

FileTable FileSystem::read_table(std::uint16_t sector) const
{
	return decode_file_table(sector, image_.sector(sector));
}

void FileSystem::write_table(const FileTable &table)
{
	encode_file_table(table, image_.writable_sector(table.sector));
}

std::uint16_t FileSystem::table_sector(std::string_view directory) const
{
	if (directory.empty()) {
		return SECTOR_ROOT;
	}
	const Vdir vdir = read_vdir();
	const auto index = vdir.find(directory);
	if (!index) {
		throw Error(std::format("no directory {}", directory));
	}
	return vdir.directories[*index].table_sector;
}

std::vector<FileTable> FileSystem::read_tables(std::uint16_t sector) const
{
	std::vector<FileTable> tables{read_table(sector)};
	while (const auto next = tables.back().next) {
		if (*next <= SECTOR_ROOT || !image_.contains(*next, 1)
			|| std::ranges::find(tables, *next, &FileTable::sector) != tables.end()) {
			throw Error(std::format("file table in sector {}: the next one, in sector {}, can't be", tables.back().sector, *next));
		}
		tables.push_back(read_table(*next));
	}
	return tables;
}

std::vector<std::pair<std::string, FileTable>> FileSystem::all_tables() const
{
	std::vector<std::pair<std::string, FileTable>> tables;
	const auto add = [&](const std::string &name, std::uint16_t sector) {
		for (FileTable &table : read_tables(sector)) {
			tables.emplace_back(name, std::move(table));
		}
	};
	add("", SECTOR_ROOT);
	for (const DirEntry &directory : read_vdir().directories) {
		add(directory.name, directory.table_sector);
	}
	return tables;
}

std::vector<bool> FileSystem::used_sectors(std::optional<Slot> except) const
{
	std::vector<bool> used(MAX_SECTOR + 1, false);
	used[0] = true;
	used[SECTOR_BOOT] = true;
	used[SECTOR_VDIR] = true;
	used[SECTOR_ROOT] = true;
	for (const auto &[name, table] : all_tables()) {
		used[table.sector] = true;
		for (std::size_t index = 0; index < table.files.size(); ++index) {
			if (except && except->table_sector == table.sector && except->index == index) {
				continue;
			}
			const FileEntry &file = table.files[index];
			for (std::uint32_t s = file.sector; s < file.sector + file.span() && s <= MAX_SECTOR; ++s) {
				used[s] = true;
			}
		}
	}
	return used;
}

FreeSpace FileSystem::free_space() const
{
	const auto used = used_sectors();
	FreeSpace space;
	std::uint32_t run = 0;
	for (std::uint32_t s = 1; s <= image_.sector_count() && s <= MAX_SECTOR; ++s) {
		if (used[s]) {
			run = 0;
			continue;
		}
		++run;
		++space.sectors;
		space.largest_run = std::max(space.largest_run, run);
	}
	return space;
}

std::uint16_t FileSystem::allocate(std::uint32_t count, const std::vector<bool> &used, bool grow)
{
	const std::uint32_t limit = grow ? MAX_SECTOR : std::min(image_.sector_count(), MAX_SECTOR);
	std::uint32_t run = 0;
	for (std::uint32_t s = 1; s <= limit; ++s) {
		run = used[s] ? 0 : run + 1;
		if (run == count) {
			image_.grow_to(s);
			return static_cast<std::uint16_t>(s - count + 1);
		}
	}
	throw Error(std::format("no run of {} free sectors in the image{}", count,
		grow ? "" : " (--grow makes the image longer)"));
}

std::vector<unsigned char> FileSystem::read_data(const FileEntry &file) const
{
	if (file.sector == 0 || file.sector + std::uint64_t{file.span()} - 1 > image_.sector_count()) {
		throw Error(std::format("{}: broken entry (sector {}, {} bytes)", file.name, file.sector, file.size));
	}
	std::vector<unsigned char> data;
	data.reserve(file.size);
	for (std::uint32_t s = file.sector; data.size() < file.size; ++s) {
		const auto bytes = image_.sector(s);
		const std::size_t part = std::min<std::size_t>(SECTOR_SIZE, file.size - data.size());
		data.insert(data.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(part));
	}
	return data;
}

void FileSystem::write_data(const FileEntry &file, std::span<const unsigned char> data)
{
	if (data.size() > static_cast<std::size_t>(file.span()) * SECTOR_SIZE) {
		throw Error(std::format("{}: {} bytes don't fit in {} sectors", file.name, data.size(), file.span()));
	}
	for (std::uint32_t i = 0; i < file.span(); ++i) {
		const auto bytes = image_.writable_sector(file.sector + i);
		std::ranges::fill(bytes, 0);
		const std::size_t at = static_cast<std::size_t>(i) * SECTOR_SIZE;
		if (at < data.size()) {
			std::ranges::copy(data.subspan(at, std::min<std::size_t>(SECTOR_SIZE, data.size() - at)), bytes.begin());
		}
	}
}

} // namespace qosfs
