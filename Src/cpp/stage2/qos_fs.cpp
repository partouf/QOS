// FileSystem for the QOS format (see qos/qos_fs.h)
#include "qos/qos_fs.h"
#include "qos/memory.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

// Internal to this file
namespace qos::qos_fs::detail {

// Does a zero-padded fixed-size name field hold exactly name?
bool name_equals(const char *field, const std::size_t field_length, const std::string_view name)
{
	if (name.empty() || name.size() > field_length) {
		return false;
	}
	for (std::size_t i = 0; i < field_length; ++i) {
		const char expected = i < name.size() ? name[i] : '\0';
		if (field[i] != expected) {
			return false;
		}
	}
	return true;
}

} // namespace qos::qos_fs::detail

using namespace qos::qos_fs::detail;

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
		if (name_equals(dir.name, fs::DIR_NAME_LENGTH, name)) {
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
		if (name_equals(entry.name, fs::NAME_LENGTH, name)) {
			file.size = entry.size;
			file.location = entry.sector - 1u;
			file.length = entry.span;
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
