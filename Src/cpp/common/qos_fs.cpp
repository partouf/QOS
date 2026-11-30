// FileSystem for the QOS format (see qos/qos_fs.h)
#include "qos/qos_fs.h"
#include "qos/memory.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace qos {

bool QosFs::read_sector(const std::uint16_t sector)
{
	return sector != 0 && device_.read(sector - 1u, 1, block_);
}

bool QosFs::find_directory(const std::string_view name, std::uint16_t &table_sector)
{
	if (!read_sector(fs::SECTOR_VDIR)) {
		return false;
	}
	const auto &vdir = *reinterpret_cast<const fs::VdirTable *>(block_);
	for (std::size_t i = 0; i < vdir.directory_count && i < fs::MAX_DIRECTORIES; ++i) {
		const auto &dir = vdir.directories[i];
		if (!name.empty() && dir.name_view() == name) {
			table_sector = dir.file_table_sector;
			return true;
		}
	}
	return false;
}

bool QosFs::find_file(const std::uint16_t table_sector, const std::string_view name, File &file)
{
	if (!read_sector(table_sector)) {
		return false;
	}
	const auto &table = *reinterpret_cast<const fs::FileTable *>(block_);
	for (std::size_t i = 0; i < table.file_count && i < fs::MAX_FILES; ++i) {
		const auto &entry = table.files[i];
		if (!name.empty() && entry.name_view() == name) {
			file.size = entry.size;
			file.location = entry.sector - 1u;
			file.length = entry.span;
			file.executable = (entry.attributes & fs::ATTR_EXECUTABLE) != 0;
			return entry.sector != 0 && entry.size <= entry.span * fs::SECTOR_SIZE;
		}
	}
	return false;
}

bool QosFs::open(const std::string_view path, File &file)
{
	const auto slash = path.find('/');
	if (slash == std::string_view::npos) {
		return find_file(fs::SECTOR_ROOT, path, file);
	}

	std::uint16_t table_sector = 0;
	return find_directory(path.substr(0, slash), table_sector)
		&& find_file(table_sector, path.substr(slash + 1), file);
}

bool QosFs::entry(const std::string_view directory, const std::uint32_t index, fs::FileEntry &entry)
{
	std::uint16_t table_sector = fs::SECTOR_ROOT;
	if (!directory.empty() && !find_directory(directory, table_sector)) {
		return false;
	}
	if (!read_sector(table_sector)) {
		return false;
	}
	const auto &table = *reinterpret_cast<const fs::FileTable *>(block_);
	if (index >= table.file_count || index >= fs::MAX_FILES) {
		return false;
	}
	entry = table.files[index];
	return true;
}

std::uint32_t QosFs::file_count(const std::string_view directory)
{
	std::uint16_t table_sector = fs::SECTOR_ROOT;
	if ((!directory.empty() && !find_directory(directory, table_sector)) || !read_sector(table_sector)) {
		return 0;
	}
	const auto count = reinterpret_cast<const fs::FileTable *>(block_)->file_count;
	return count < fs::MAX_FILES ? count : fs::MAX_FILES;
}

bool QosFs::directory(const std::uint32_t index, fs::DirEntry &entry)
{
	if (!read_sector(fs::SECTOR_VDIR)) {
		return false;
	}
	const auto &vdir = *reinterpret_cast<const fs::VdirTable *>(block_);
	if (index >= vdir.directory_count || index >= fs::MAX_DIRECTORIES) {
		return false;
	}
	entry = vdir.directories[index];
	return true;
}

bool QosFs::is_directory(const std::string_view name)
{
	std::uint16_t table_sector = 0;
	return find_directory(name, table_sector);
}

bool QosFs::read(const File &file, void *buffer)
{
	auto *out = static_cast<std::uint8_t *>(buffer);
	const std::uint32_t full = file.size / fs::SECTOR_SIZE;
	const std::uint32_t tail = file.size % fs::SECTOR_SIZE;

	if (full > 0 && !device_.read(file.location, full, out)) {
		return false;
	}
	if (tail > 0) {
		// the last block goes through block_, so nothing is written past file.size
		if (!device_.read(file.location + full, 1, block_)) {
			return false;
		}
		memcpy(out + full * fs::SECTOR_SIZE, block_, tail);
	}
	return true;
}

} // namespace qos
