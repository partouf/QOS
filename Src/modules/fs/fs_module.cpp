// The ring 0 module fs: files for programs (interface: qos/modules/fs.h).
// QKernel loads it from the file fs, after the module ata it imports from.
//
// Its init() picks where files come from:
//   - the first ATA disk the module ata found: a QosFs on it, read through
//     ata::read (a call straight into the module ata), so every file of
//     the disk's QOS file system, read when asked
//   - otherwise (no disk, e.g. booted from a floppy) the boot files the
//     kernel hands it (module_api::Environment), already in memory; their
//     paths ("bin/ls") give the directories
//
// With a disk it subscribes to the module ata's events for that disk
// (ata::TOPIC); for testing, fs::write prints how many arrived and the
// last one (QKernel's module debug).
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/modules/fs.h"
#include "qos/storage/block_device.h"
#include "qos/storage/fs.h"
#include "qos/memory.h"
#include "qos/abi/module_api.h"
#include "qos/storage/qos_fs.h"

#include <cstdint>
#include <new>
#include <span>
#include <string_view>

namespace fs::detail {

// An ATA disk of the module ata as a BlockDevice, for QosFs
class AtaBlocks final : public qos::storage::BlockDevice {
public:
	constexpr AtaBlocks() = default;
	constexpr void attach(const std::uint32_t disk, const std::uint32_t sectors)
	{
		disk_ = disk;
		sectors_ = sectors;
	}

	std::uint32_t block_size() const override { return qos::storage::fs::SECTOR_SIZE; }
	std::uint32_t block_count() const override { return sectors_; }
	bool read(const std::uint32_t lba, const std::uint32_t count, void *buffer) override
	{
		return ata::read(disk_, lba, count, std::span<char>{static_cast<char *>(buffer), count * qos::storage::fs::SECTOR_SIZE});
	}
	bool write(const std::uint32_t lba, const std::uint32_t count, const void *buffer) override
	{
		// BlockDevice::write is done when it is on the medium
		return ata::write(disk_, lba, count,
			std::span<const char>{static_cast<const char *>(buffer), count * qos::storage::fs::SECTOR_SIZE})
			&& ata::flush(disk_);
	}

private:
	std::uint32_t disk_ = 0;
	std::uint32_t sectors_ = 0;
};

AtaBlocks blocks;	// constant-initialised
// The QosFs on blocks, made by init() (its constructor isn't constexpr:
// nothing runs global constructors in a module)
alignas(qos::storage::QosFs) unsigned char disk_fs_storage[sizeof(qos::storage::QosFs)];
qos::storage::QosFs *disk_fs;	// nullptr: no disk, use the boot files

// The boot files, from init()
const qos::BootFile *files;
std::uint32_t file_count;

// fs's mailbox, subscribed to ata::TOPIC for the disk (events::NONE: none)
std::uint32_t mailbox = events::NONE;

// "0x" and value as 8 hex digits into out
void hex(const std::uint32_t value, char *out)
{
	constexpr char DIGITS[] = "0123456789ABCDEF";
	out[0] = '0';
	out[1] = 'x';
	for (std::uint32_t i = 0; i < 8; ++i) {
		out[2 + i] = DIGITS[(value >> (28 - 4 * i)) & 0xF];
	}
}

// Take every waiting event out of the mailbox; print how many and the
// last one: "fs: 0x00000002 ata events, last: disk 0x00000000 sectors
// 0x000000F1+0x00000001" (first sector + count; 78 characters, one line)
void report_events()
{
	if (mailbox == events::NONE) {
		return;
	}
	std::uint32_t count = 0;
	events::Event event{};
	events::Event last{};
	while (events::receive(mailbox, event)) {
		last = event;
		++count;
	}
	char line[] = "fs: 0x________ ata events, last: disk 0x________ sectors 0x________+0x________\n";
	hex(count, line + 4);
	hex(last.key, line + 38);
	hex(static_cast<std::uint32_t>(last.data[0]), line + 57);
	hex(static_cast<std::uint32_t>(last.data[1]), line + 68);
	debug::print(count == 0 ? std::string_view{"fs: no ata events\n"} : std::string_view{line, sizeof(line) - 1});
}

std::uint32_t init(const qos::module_api::Environment &environment)
{
	files = environment.files;
	file_count = environment.file_count;
	for (std::uint32_t i = 0; i < 4; ++i) {
		const auto sectors = ata::sectors(i);
		if (sectors != 0) {
			blocks.attach(i, sectors);
			disk_fs = new (disk_fs_storage) qos::storage::QosFs{blocks};
			mailbox = events::new_mailbox();
			if (mailbox == events::NONE
				|| events::subscribe(mailbox, events::find_topic(ata::TOPIC), i) == events::NONE) {
				return 1;
			}
			break;
		}
	}
	return 0;
}

// nullptr if there is none
const qos::BootFile *find_boot_file(const std::string_view path)
{
	for (std::uint32_t i = 0; i < file_count; ++i) {
		if (files[i].path_view() == path) {
			return &files[i];
		}
	}
	return nullptr;
}

// "bin/ls" -> "bin" and "ls"; "ls" -> "" and "ls"
std::string_view directory_of(const std::string_view path)
{
	const auto slash = path.find('/');
	return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}
std::string_view name_of(const std::string_view path)
{
	const auto slash = path.find('/');
	return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// Whether some boot file lies in directory
bool is_boot_directory(const std::string_view directory)
{
	for (std::uint32_t i = 0; i < file_count; ++i) {
		if (!directory.empty() && directory_of(files[i].path_view()) == directory) {
			return true;
		}
	}
	return false;
}

// Entry index of a directory of the boot files: in a directory, the files
// under it; in the root, the files without a directory and then each
// directory once (in the order of its first file)
bool boot_entry(const std::string_view directory, std::uint32_t index, std::string_view &name, std::uint32_t &size,
	fs::Type &type, std::uint32_t &flags)
{
	for (std::uint32_t i = 0; i < file_count; ++i) {
		const auto path = files[i].path_view();
		if (directory_of(path) == directory && index-- == 0) {
			name = name_of(path);
			size = files[i].size;
			type = fs::Type::REGULAR;
			flags = files[i].executable ? fs::EXECUTABLE : 0;
			return true;
		}
	}
	if (!directory.empty()) {
		return false;
	}
	for (std::uint32_t i = 0; i < file_count; ++i) {
		const auto dir = directory_of(files[i].path_view());
		bool first = !dir.empty();
		for (std::uint32_t j = 0; j < i && first; ++j) {
			first = directory_of(files[j].path_view()) != dir;
		}
		if (first && index-- == 0) {
			name = dir;
			size = fs::NO_SIZE;
			type = fs::Type::DIRECTORY;
			return true;
		}
	}
	return false;
}

} // namespace fs::detail

bool fs::exists(const std::string_view path)
{
	Entry entry;
	return fs::status(path, entry);
}

// What path names, as an Entry (false if nothing): the root, a directory or
// a file, from the disk or the boot files
bool fs::status(const std::string_view path, const std::span<char> out)
{
	if (out.size() != sizeof(Entry)) {
		return false;
	}
	Entry result{};
	result.size = NO_SIZE;
	if (path.empty()) {
		result.type = Type::DIRECTORY;	// the root
	} else if (detail::disk_fs != nullptr) {
		qos::storage::FileSystem::File file;
		if (detail::disk_fs->open(path, file)) {
			result.type = Type::REGULAR;
			result.size = file.size;
			result.flags = file.executable ? EXECUTABLE : 0;
		} else if (detail::disk_fs->is_directory(path)) {
			result.type = Type::DIRECTORY;
		} else {
			return false;
		}
	} else if (const auto *file = detail::find_boot_file(path)) {
		result.type = Type::REGULAR;
		result.size = file->size;
		result.flags = file->executable ? EXECUTABLE : 0;
	} else if (detail::is_boot_directory(path)) {
		result.type = Type::DIRECTORY;
	} else {
		return false;
	}
	const auto name = detail::name_of(path);
	result.name_length = name.size();
	memcpy(result.name, name.data(), name.size() < sizeof(result.name) ? name.size() : sizeof(result.name));
	memcpy(out.data(), &result, sizeof(result));	// the program's buffer need not be aligned
	return true;
}

std::uint32_t fs::size(const std::string_view path)
{
	if (detail::disk_fs != nullptr) {
		qos::storage::FileSystem::File file;
		return detail::disk_fs->open(path, file) ? file.size : NO_SIZE;
	}
	const auto *file = detail::find_boot_file(path);
	return file != nullptr ? file->size : NO_SIZE;
}

std::uint32_t fs::read(const std::string_view path, const std::uint32_t offset, const std::span<char> buffer)
{
	if (detail::disk_fs != nullptr) {
		qos::storage::FileSystem::File file;
		std::uint32_t done = 0;
		if (!detail::disk_fs->open(path, file)
			|| !detail::disk_fs->read(file, offset, buffer.data(), buffer.size(), done)) {
			return NO_SIZE;
		}
		return done;
	}
	const auto *file = detail::find_boot_file(path);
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

std::uint32_t fs::write(const std::string_view path, const std::uint32_t offset, const std::span<const char> data)
{
	std::uint32_t done = 0;
	const bool ok = detail::disk_fs != nullptr && detail::disk_fs->write(path, offset, data.data(), data.size(), done);
	detail::report_events();
	return ok ? done : NO_SIZE;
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
	std::uint32_t flags = 0;
	qos::storage::fs::FileEntry file_entry;
	qos::storage::fs::DirEntry dir_entry;
	if (detail::disk_fs != nullptr) {
		const auto table_files = detail::disk_fs->file_count(directory);
		if (index < table_files) {
			if (!detail::disk_fs->file_entry(directory, index, file_entry)) {
				return false;
			}
			name = file_entry.name_view();
			size = file_entry.size;
			flags = (file_entry.attributes & qos::storage::fs::ATTR_EXECUTABLE) != 0 ? EXECUTABLE : 0;
		} else if (directory.empty() && detail::disk_fs->vdir_entry(index - table_files, dir_entry)) {
			name = dir_entry.name_view();
			size = NO_SIZE;
			type = Type::DIRECTORY;
		} else {
			return false;
		}
	} else if (!detail::boot_entry(directory, index, name, size, type, flags)) {
		return false;
	}
	Entry result{};
	result.type = type;
	result.size = size;
	result.flags = flags;
	result.name_length = name.size();
	memcpy(result.name, name.data(), name.size() < sizeof(result.name) ? name.size() : sizeof(result.name));
	memcpy(out.data(), &result, sizeof(result));	// the program's buffer need not be aligned
	return true;
}

namespace fs::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<fs::exists>("exists"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::span<char>)>(fs::status)>("status"),
	qos::module_api::export_function<fs::size>("size"),
	qos::module_api::export_function<fs::read>("read"),
	qos::module_api::export_function<fs::write>("write"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<char>)>(fs::entry)>("entry"),
};

} // namespace fs::detail

QOS_MODULE("fs", fs::detail::EXPORTS, fs::detail::init, 0);
