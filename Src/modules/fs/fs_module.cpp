// The ring 0 module fs: files for programs (interface: qos/modules/fs.h).
// QKernel loads it from the file fs, after the module ata it imports from.
//
// Its init() picks where files come from:
//   - the first ATA disk the module ata found: a QosFs on it, read through
//     ata::read (a call straight into the module ata), so every file of
//     the disk's QOS file system, read when asked
//   - otherwise (no disk, e.g. booted from a floppy) the boot files the
//     kernel hands it (module_api::Environment), already in memory
#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/block_device.h"
#include "qos/fs.h"
#include "qos/memory.h"
#include "qos/module_api.h"
#include "qos/qos_fs.h"

#include <cstdint>
#include <new>
#include <span>
#include <string_view>

namespace fs::detail {

// An ATA disk of the module ata as a BlockDevice, for QosFs
class AtaBlocks final : public qos::BlockDevice {
public:
	constexpr AtaBlocks() = default;
	constexpr void attach(const std::uint32_t disk, const std::uint32_t sectors)
	{
		disk_ = disk;
		sectors_ = sectors;
	}

	std::uint32_t block_size() const override { return qos::fs::SECTOR_SIZE; }
	std::uint32_t block_count() const override { return sectors_; }
	bool read(const std::uint32_t lba, const std::uint32_t count, void *buffer) override
	{
		return ata::read(disk_, lba, count, std::span<char>{static_cast<char *>(buffer), count * qos::fs::SECTOR_SIZE});
	}

private:
	std::uint32_t disk_ = 0;
	std::uint32_t sectors_ = 0;
};

AtaBlocks blocks;	// constant-initialised
// The QosFs on blocks, made by init() (its constructor isn't constexpr:
// nothing runs global constructors in a module)
alignas(qos::QosFs) unsigned char disk_storage[sizeof(qos::QosFs)];
qos::QosFs *disk;	// nullptr: no disk, use the boot files

// The boot files, from init()
const qos::BootFile *files;
std::uint32_t file_count;

std::uint32_t init(const qos::module_api::Environment &environment)
{
	files = environment.files;
	file_count = environment.file_count;
	for (std::uint32_t i = 0; i < 4; ++i) {
		const auto sectors = ata::sectors(i);
		if (sectors != 0) {
			blocks.attach(i, sectors);
			disk = new (disk_storage) qos::QosFs{blocks};
			break;
		}
	}
	return 0;
}

// The boot file with this name, nullptr if there is none
const qos::BootFile *find(const std::string_view path)
{
	for (std::uint32_t i = 0; i < file_count; ++i) {
		if (files[i].name_view() == path) {
			return &files[i];
		}
	}
	return nullptr;
}

} // namespace fs::detail

bool fs::exists(const std::string_view path)
{
	return type(path) != Type::NOT_FOUND;
}

fs::Type fs::type(const std::string_view path)
{
	if (detail::disk != nullptr) {
		qos::FileSystem::File file;
		if (detail::disk->open(path, file)) {
			return Type::REGULAR;
		}
		return detail::disk->is_directory(path) ? Type::DIRECTORY : Type::NOT_FOUND;
	}
	return detail::find(path) != nullptr ? Type::REGULAR : Type::NOT_FOUND;
}

std::uint32_t fs::size(const std::string_view path)
{
	if (detail::disk != nullptr) {
		qos::FileSystem::File file;
		return detail::disk->open(path, file) ? file.size : NO_SIZE;
	}
	const auto *file = detail::find(path);
	return file != nullptr ? file->size : NO_SIZE;
}

std::uint32_t fs::read(const std::string_view path, const std::uint32_t offset, const std::span<char> buffer)
{
	if (detail::disk != nullptr) {
		qos::FileSystem::File file;
		std::uint32_t done = 0;
		if (!detail::disk->open(path, file)
			|| !detail::disk->read(file, offset, buffer.data(), buffer.size(), done)) {
			return NO_SIZE;
		}
		return done;
	}
	const auto *file = detail::find(path);
	if (file == nullptr) {
		return NO_SIZE;
	}
	if (offset >= file->size) {
		return 0;
	}
	const std::uint32_t count = buffer.size() < file->size - offset ? buffer.size() : file->size - offset;
	memcpy(buffer.data(), reinterpret_cast<const char *>(file->address) + offset, count);
	return count;
}

// A directory's files; the root also lists the VDIR table's directories,
// after its files (QOS directories hang off the root only)
bool fs::entry(const std::string_view directory, const std::uint32_t index, const std::span<char> out)
{
	if (out.size() != sizeof(Entry)) {
		return false;
	}
	std::string_view name;
	std::uint32_t size = 0;
	Type type = Type::REGULAR;
	qos::fs::FileEntry file_entry;
	qos::fs::DirEntry dir_entry;
	if (detail::disk != nullptr) {
		const auto files = detail::disk->file_count(directory);
		if (index < files) {
			if (!detail::disk->entry(directory, index, file_entry)) {
				return false;
			}
			name = file_entry.name_view();
			size = file_entry.size;
		} else if (directory.empty() && detail::disk->directory(index - files, dir_entry)) {
			name = dir_entry.name_view();
			size = NO_SIZE;
			type = Type::DIRECTORY;
		} else {
			return false;
		}
	} else {
		if (!directory.empty() || index >= detail::file_count) {
			return false;
		}
		name = detail::files[index].name_view();
		size = detail::files[index].size;
	}
	Entry result{};
	result.type = type;
	result.size = size;
	result.name_length = name.size();
	memcpy(result.name, name.data(), name.size() < sizeof(result.name) ? name.size() : sizeof(result.name));
	memcpy(out.data(), &result, sizeof(result));	// the program's buffer need not be aligned
	return true;
}

namespace fs::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<fs::exists>("exists"),
	qos::module_api::export_function<fs::type>("type"),
	qos::module_api::export_function<fs::size>("size"),
	qos::module_api::export_function<fs::read>("read"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<char>)>(fs::entry)>("entry"),
};

} // namespace fs::detail

QOS_MODULE("fs", fs::detail::EXPORTS, fs::detail::init, 0);
