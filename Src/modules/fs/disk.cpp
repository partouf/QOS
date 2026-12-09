// The files of the disk (disk.h)
//
// With an ATA disk, fs subscribes to the module ata's events for it
// (ata::TOPIC); writes take them out again (nothing uses them yet).
#include "disk.h"

#include "block_devices.h"
#include "call_log.h"
#include "fat16.h"
#include "fat32.h"
#include "layer.h"

#include "qos/text_line.h"
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/storage/fs.h"
#include "qos/storage/qos_fs.h"

#include <cstdint>
#include <new>
#include <span>
#include <string_view>

namespace fs::disk::detail {

block_devices::AtaBlocks boot_blocks;	// constant-initialised
block_devices::RamBlocks ram_blocks;	// constant-initialised
block_devices::AtaBlocks fat_blocks;
constinit fat16::Volume fat16_volume;
constinit fat32::Volume fat32_volume;
fat::Volume *fat_volume = nullptr;	// one of the two, or none
// The QosFs, made by attach() (its constructor isn't constexpr: nothing
// runs global constructors in a module)
alignas(qos::storage::QosFs) unsigned char qos_fs_storage[sizeof(qos::storage::QosFs)];
qos::storage::QosFs *qos_fs;

// fs's mailbox, subscribed to ata::TOPIC for the disk (events::NONE: none)
std::uint32_t mailbox = events::NONE;

void take_events()
{
	if (mailbox == events::NONE) {
		return;
	}
	events::Event event{};
	while (events::receive(mailbox, event)) {
	}
}

// A FAT volume (FAT16 or FAT32) at first_sector of disk, at most sectors
// long; if there is one, it is fat_volume from now on, with one line
// about it: "fs: files from FAT32 on disk 5, partition at sector 2048,
// label SIXHUNDREDM, 157059 clusters of 4096 bytes"
bool open_fat_volume(const ata::Disk disk, const std::uint32_t first_sector, const std::uint32_t sectors)
{
	fat_blocks.attach(disk, ata::sectors(disk));
	fat::Volume *opened = nullptr;
	if (fat16_volume.open(fat_blocks, first_sector, sectors) == fat::Refusal::NONE) {
		opened = &fat16_volume;
	} else if (fat32_volume.open(fat_blocks, first_sector, sectors) == fat::Refusal::NONE) {
		opened = &fat32_volume;
	}
	if (opened == nullptr) {
		return false;
	}
	fat_volume = opened;
	qos::TextLine line;
	line.add("fs: files from ").add(opened->kind()).add(" on disk ").add_number(static_cast<std::uint32_t>(disk));
	if (first_sector != 0) {
		line.add(", partition at sector ").add_number(first_sector);
	}
	line.add(", label ").add(opened->label()).add(", ").add_number(opened->cluster_count()).add(" clusters of ");
	line.add_number(opened->cluster_bytes()).add(" bytes\n");
	debug::print(line.view());
	return true;
}

// The first FAT volume on another disk than the boot disk, from now on the
// source of every file: a disk without a partition table as a whole, else
// each partition the module ata found (MBR or GPT), in order
void find_fat_volume(const ata::Disk boot_disk)
{
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		const auto disk = static_cast<ata::Disk>(number);
		ata::Table table;
		if (disk == boot_disk || ata::sectors(disk) == 0 || !ata::table(disk, table)) {
			continue;
		}
		if (table.scheme == ata::Scheme::NONE) {
			if (open_fat_volume(disk, 0, ata::sectors(disk))) {
				return;
			}
			continue;
		}
		for (std::uint32_t index = 0; index < table.count; ++index) {
			ata::Partition partition;
			// fs reaches the first 2^32 sectors of a disk (ata::read)
			if (!ata::partition(disk, index, partition) || partition.first_sector + partition.sectors > 0xFFFFFFFFu) {
				continue;
			}
			if (open_fat_volume(disk, static_cast<std::uint32_t>(partition.first_sector),
					static_cast<std::uint32_t>(partition.sectors))) {
				return;
			}
		}
	}
}

// Whether disk holds the QOS file system QOS booted from (its root has
// QKernel); if so, qos_fs is on it from now on. On another disk the root
// table is whatever its sector 3 holds: QosFs only reads it, within bounds.
bool is_boot_disk(const ata::Disk disk, const std::uint32_t sectors)
{
	boot_blocks.attach(disk, sectors);
	qos_fs = new (qos_fs_storage) qos::storage::QosFs{boot_blocks};
	qos::storage::FileSystem::File kernel;
	return qos_fs->open("QKernel", kernel);
}

// A FAT entry as an fs::Entry. FAT has no "executable": every file is
// (as Linux shows FAT files by default); the program loader checks it.
Entry entry_of(const fat::Found &found)
{
	if (found.is_directory()) {
		return layers::entry_named(found.name_view(), Type::DIRECTORY, NO_SIZE);
	}
	auto result = layers::entry_named(found.name_view(), Type::REGULAR, found.entry.size);
	result.flags = EXECUTABLE;
	return result;
}

bool fat_status(const std::string_view path, Entry &result)
{
	fat::Found found;
	bool is_root = false;
	if (!fat_volume->lookup(path, found, is_root)) {
		return false;
	}
	if (is_root) {
		result = Entry{};
		result.type = Type::DIRECTORY;
		result.size = NO_SIZE;
		return true;
	}
	result = entry_of(found);
	return true;
}

bool qos_fs_status(const std::string_view path, Entry &result)
{
	qos::storage::FileSystem::File file;
	if (!path.empty() && qos_fs->open(path, file)) {	// "": the root
		result = layers::entry_named(layers::name_of(path), Type::REGULAR, file.size);
		result.flags = file.executable ? EXECUTABLE : 0;
	} else if (path.empty() || qos_fs->is_directory(path)) {
		result = layers::entry_named(layers::name_of(path), Type::DIRECTORY, NO_SIZE);
	} else {
		return false;
	}
	return true;
}

// The first cluster of the directory at path (fat::ROOT for ""); false
// if it isn't one
bool fat_directory(const std::string_view path, std::uint32_t &directory)
{
	fat::Found found;
	bool is_root = false;
	if (!fat_volume->lookup(path, found, is_root) || (!is_root && !found.is_directory())) {
		return false;
	}
	directory = is_root ? fat::ROOT : found.first_cluster();
	return true;
}

bool fat_entry(const std::string_view directory, const std::uint32_t index, Entry &result)
{
	std::uint32_t cluster;
	fat::Found found;
	if (!fat_directory(directory, cluster) || !fat_volume->entry(cluster, index, found)) {
		return false;
	}
	result = entry_of(found);
	return true;
}

bool qos_fs_entry(const std::string_view directory, const std::uint32_t index, Entry &result)
{
	std::string_view name;
	std::uint32_t size = 0;
	Type type = Type::REGULAR;
	std::uint32_t flags = 0;
	qos::storage::fs::FileEntry file_entry;
	qos::storage::fs::DirEntry dir_entry;
	const auto table_files = qos_fs->file_count(directory);
	if (index < table_files) {
		if (!qos_fs->file_entry(directory, index, file_entry)) {
			return false;
		}
		name = file_entry.name_view();
		size = file_entry.size;
		flags = (file_entry.attributes & qos::storage::fs::ATTR_EXECUTABLE) != 0 ? EXECUTABLE : 0;
	} else if (directory.empty() && qos_fs->vdir_entry(index - table_files, dir_entry)) {
		name = dir_entry.name_view();
		size = NO_SIZE;
		type = Type::DIRECTORY;
	} else {
		return false;
	}
	result = layers::entry_named(name, type, size);
	result.flags = flags;
	return true;
}

} // namespace fs::disk::detail

namespace fs::disk {

bool attach(const qos::module_api::Environment &environment)
{
	namespace detail = fs::disk::detail;
	if (environment.ram_disk != nullptr) {
		detail::ram_blocks.attach(environment.ram_disk, environment.ram_disk_sectors);
		detail::qos_fs = new (detail::qos_fs_storage) qos::storage::QosFs{detail::ram_blocks};
		debug::print("fs: files from the boot disk in memory\n");
		return true;
	}
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		const auto disk = static_cast<ata::Disk>(number);
		const auto sectors = ata::sectors(disk);
		if (sectors != 0 && detail::is_boot_disk(disk, sectors)) {
			detail::mailbox = events::new_mailbox();
			if (detail::mailbox == events::NONE
				|| events::subscribe(detail::mailbox, events::find_topic(ata::TOPIC), number) == events::NONE) {
				return false;
			}
			detail::find_fat_volume(disk);
			return true;
		}
	}
	return false;	// no disk: nothing to serve
}

bool status(const std::string_view path, Entry &result)
{
	return detail::fat_volume != nullptr ? detail::fat_status(path, result) : detail::qos_fs_status(path, result);
}

std::uint32_t size(const std::string_view path)
{
	Entry entry;
	return disk::status(path, entry) && entry.type == Type::REGULAR ? entry.size : NO_SIZE;
}

std::uint32_t read(const std::string_view path, const std::uint32_t offset, const std::span<char> buffer)
{
	std::uint32_t done = 0;
	if (detail::fat_volume != nullptr) {
		fat::Found found;
		bool is_root = false;
		if (!detail::fat_volume->lookup(path, found, is_root) || is_root || found.is_directory()
			|| !detail::fat_volume->read(found.entry, offset, buffer.data(), buffer.size(), done)) {
			return NO_SIZE;
		}
		return done;
	}
	// a line before (the disk commands it causes follow it) and one after
	qos::TextLine request;
	request.add("fs: read ").add(path).add(" at ").add_number(offset).add(", ").add_number(buffer.size()).add(" bytes\n");
	debug::log(request.view());
	qos::storage::FileSystem::File file;
	if (!detail::qos_fs->open(path, file) || !detail::qos_fs->read(file, offset, buffer.data(), buffer.size(), done)) {
		call_log::call("read", path, {}, "failed");
		return NO_SIZE;
	}
	qos::TextLine result;
	result.add("fs: read ").add(path).add(": ").add_number(done).add(" bytes read\n");
	debug::log(result.view());
	return done;
}

std::uint32_t write(const std::string_view path, const std::uint32_t offset, const std::span<const char> data)
{
	std::uint32_t done = 0;
	if (detail::fat_volume != nullptr) {
		return detail::fat_volume->write(path, offset, data.data(), data.size(), done) ? done : NO_SIZE;
	}
	// a line before (the disk commands it causes follow it) and one after
	qos::TextLine request;
	request.add("fs: write ").add(path).add(" at ").add_number(offset).add(", ").add_number(data.size()).add(" bytes\n");
	debug::log(request.view());
	const bool ok = detail::qos_fs->write(path, offset, data.data(), data.size(), done);
	detail::take_events();
	qos::TextLine result;
	result.add("fs: write ").add(path).add(ok ? ": " : ": failed after ").add_number(done).add(" bytes written\n");
	debug::log(result.view());
	return ok ? done : NO_SIZE;
}

bool create(const std::string_view path)
{
	const bool done = detail::fat_volume != nullptr ? detail::fat_volume->create(path) : detail::qos_fs->create(path);
	call_log::call("create", path, {}, done ? "done" : "failed");
	return done;
}

bool remove(const std::string_view path)
{
	const bool done = detail::fat_volume != nullptr ? detail::fat_volume->remove(path) : detail::qos_fs->remove(path);
	call_log::call("remove", path, {}, done ? "done" : "failed");
	return done;
}

bool rename(const std::string_view from, const std::string_view to)
{
	const bool done = detail::fat_volume != nullptr ? detail::fat_volume->rename(from, to) : detail::qos_fs->rename(from, to);
	call_log::call("rename", from, to, done ? "done" : "failed");
	return done;
}

bool set_flags(const std::string_view path, const std::uint32_t flags)
{
	Entry entry;
	if (!disk::status(path, entry) || entry.type != Type::REGULAR) {
		return false;
	}
	if (detail::fat_volume != nullptr) {
		return entry.flags == flags;
	}
	const bool done = detail::qos_fs->set_executable(path, (flags & EXECUTABLE) != 0);
	call_log::call((flags & EXECUTABLE) != 0 ? "set executable" : "set not executable", path, {}, done ? "done" : "failed");
	return done;
}

bool entry(const std::string_view directory, const std::uint32_t index, Entry &result)
{
	return detail::fat_volume != nullptr ? detail::fat_entry(directory, index, result)
		: detail::qos_fs_entry(directory, index, result);
}

} // namespace fs::disk
