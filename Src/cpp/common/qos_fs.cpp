// FileSystem for the QOS format (see qos/storage/qos_fs.h)
#include "qos/storage/qos_fs.h"
#include "qos/memory.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace qos::storage {

bool QosFs::read_table_sector(const std::uint16_t sector)
{
	return sector != 0 && device_.read(sector - 1u, 1, block_);
}

bool QosFs::find_directory(const std::string_view name, std::uint16_t &table_sector)
{
	if (!read_table_sector(fs::SECTOR_VDIR)) {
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

bool QosFs::locate(const std::string_view path, std::uint16_t &table_sector, std::uint32_t &index)
{
	const auto slash = path.find('/');
	table_sector = fs::SECTOR_ROOT;
	if (slash != std::string_view::npos && !find_directory(path.substr(0, slash), table_sector)) {
		return false;
	}
	const auto name = slash == std::string_view::npos ? path : path.substr(slash + 1);
	if (name.empty() || !read_table_sector(table_sector)) {
		return false;
	}
	const auto &table = *reinterpret_cast<const fs::FileTable *>(block_);
	for (std::uint32_t i = 0; i < table.file_count && i < fs::MAX_FILES; ++i) {
		if (table.files[i].name_view() == name) {
			index = i;
			return true;
		}
	}
	return false;
}

bool QosFs::open(const std::string_view path, File &file)
{
	std::uint16_t table_sector = 0;
	std::uint32_t index = 0;
	if (!locate(path, table_sector, index)) {
		return false;
	}
	const auto &entry = reinterpret_cast<const fs::FileTable *>(block_)->files[index];
	file.size = entry.size;
	file.first_block = entry.sector - 1u;
	file.executable = (entry.attributes & fs::ATTR_EXECUTABLE) != 0;
	return entry.sector != 0 && entry.size <= entry.span * fs::SECTOR_SIZE;
}

bool QosFs::read(const File &file, std::uint32_t offset, void *buffer, std::uint32_t count, std::uint32_t &done)
{
	done = 0;
	if (offset >= file.size) {
		return true;
	}
	if (count > file.size - offset) {
		count = file.size - offset;
	}
	auto *out = static_cast<std::uint8_t *>(buffer);
	while (done < count) {
		const std::uint32_t block = file.first_block + offset / fs::SECTOR_SIZE;
		const std::uint32_t within = offset % fs::SECTOR_SIZE;
		const std::uint32_t left = count - done;
		if (within == 0 && left >= fs::SECTOR_SIZE) {
			const std::uint32_t blocks = left / fs::SECTOR_SIZE;
			if (!device_.read(block, blocks, out + done)) {
				return false;
			}
			done += blocks * fs::SECTOR_SIZE;
			offset += blocks * fs::SECTOR_SIZE;
		} else {
			if (!device_.read(block, 1, block_)) {
				return false;
			}
			const std::uint32_t part = fs::SECTOR_SIZE - within < left ? fs::SECTOR_SIZE - within : left;
			memcpy(out + done, block_ + within, part);
			done += part;
			offset += part;
		}
	}
	return true;
}

bool QosFs::write(const std::string_view path, const std::uint32_t offset, const void *buffer, std::uint32_t count,
	std::uint32_t &done)
{
	done = 0;
	std::uint16_t table_sector = 0;
	std::uint32_t index = 0;
	if (!locate(path, table_sector, index)) {
		return false;
	}
	const auto entry = reinterpret_cast<const fs::FileTable *>(block_)->files[index];	// a copy: block_ is reused
	const std::uint32_t capacity = entry.span * fs::SECTOR_SIZE < 0xFFFF ? entry.span * fs::SECTOR_SIZE : 0xFFFF;
	if (entry.attributes == fs::ATTR_CORE || entry.sector == 0 || entry.size > capacity || offset > entry.size) {
		return false;
	}
	if (count > capacity - offset) {
		count = capacity - offset;
	}

	// The data: whole sectors straight from buffer, partial ones read,
	// changed and written back through block_
	const std::uint32_t location = entry.sector - 1u;
	const auto *in = static_cast<const std::uint8_t *>(buffer);
	std::uint32_t at = offset;
	while (done < count) {
		const std::uint32_t block = location + at / fs::SECTOR_SIZE;
		const std::uint32_t within = at % fs::SECTOR_SIZE;
		const std::uint32_t left = count - done;
		if (within == 0 && left >= fs::SECTOR_SIZE) {
			const std::uint32_t blocks = left / fs::SECTOR_SIZE;
			if (!device_.write(block, blocks, in + done)) {
				return false;
			}
			done += blocks * fs::SECTOR_SIZE;
			at += blocks * fs::SECTOR_SIZE;
		} else {
			const std::uint32_t part = fs::SECTOR_SIZE - within < left ? fs::SECTOR_SIZE - within : left;
			if (!device_.read(block, 1, block_)) {
				return false;
			}
			memcpy(block_ + within, in + done, part);
			if (!device_.write(block, 1, block_)) {
				return false;
			}
			done += part;
			at += part;
		}
	}

	// Then the size, if it grew: after the data, so the entry never covers
	// bytes that aren't written yet
	if (offset + count > entry.size) {
		if (!read_table_sector(table_sector)) {
			return false;
		}
		reinterpret_cast<fs::FileTable *>(block_)->files[index].size = static_cast<std::uint16_t>(offset + count);
		if (!device_.write(table_sector - 1u, 1, block_)) {
			return false;
		}
	}
	return true;
}

bool QosFs::file_entry(const std::string_view directory, const std::uint32_t index, fs::FileEntry &entry)
{
	std::uint16_t table_sector = fs::SECTOR_ROOT;
	if (!directory.empty() && !find_directory(directory, table_sector)) {
		return false;
	}
	if (!read_table_sector(table_sector)) {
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
	if ((!directory.empty() && !find_directory(directory, table_sector)) || !read_table_sector(table_sector)) {
		return 0;
	}
	const auto count = reinterpret_cast<const fs::FileTable *>(block_)->file_count;
	return count < fs::MAX_FILES ? count : fs::MAX_FILES;
}

bool QosFs::vdir_entry(const std::uint32_t index, fs::DirEntry &entry)
{
	if (!read_table_sector(fs::SECTOR_VDIR)) {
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

	if (full > 0 && !device_.read(file.first_block, full, out)) {
		return false;
	}
	if (tail > 0) {
		// the last block goes through block_, so nothing is written past file.size
		if (!device_.read(file.first_block + full, 1, block_)) {
			return false;
		}
		memcpy(out + full * fs::SECTOR_SIZE, block_, tail);
	}
	return true;
}

} // namespace qos::storage
