// The ring 0 module fs: files for programs (interface: qos/modules/fs.h).
// QKernel loads it from the file fs, after the module ata it imports from.
//
// Files come from the first ATA disk the module ata found: a QosFs on it,
// read through ata::read (a call straight into the module ata), so every
// file of the disk's QOS file system, read when asked. Without a disk its
// init() fails and the module isn't installed (QOS boots from an IDE disk;
// QKernel loads its other modules and the programs through fs).
//
// When the boot disk is in memory (Environment::ram_disk: memdisk, e.g.
// from GRUB on a machine whose disks are SATA/AHCI, which ata can't
// reach), the QosFs is on that memory instead, and ata isn't used: writes
// stay in memory until the machine restarts.
//
// With a disk it subscribes to the module ata's events for that disk
// (ata::TOPIC); fs::write takes them out again (nothing uses them yet).
//
// Layers (Docs/FsLayers.md): every export first looks the path up in the
// calling program's mounts (mounts.cpp); under a mount point its layer
// answers (layer.h; memory_layer.cpp, program_layer.cpp, device_layer.cpp),
// anywhere else the disk, as before.
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/storage/block_device.h"
#include "qos/storage/fs.h"
#include "qos/memory.h"
#include "qos/text_line.h"
#include "qos/abi/module_api.h"
#include "qos/storage/qos_fs.h"
#include "fat16.h"
#include "fat32.h"
#include "layer.h"
#include "mounts.h"

#include <cstdint>
#include <new>
#include <optional>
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

// The boot disk in memory as a BlockDevice
class RamBlocks final : public qos::storage::BlockDevice {
public:
	constexpr RamBlocks() = default;
	constexpr void attach(std::uint8_t *image, const std::uint32_t sectors)
	{
		image_ = image;
		sectors_ = sectors;
	}

	std::uint32_t block_size() const override { return qos::storage::fs::SECTOR_SIZE; }
	std::uint32_t block_count() const override { return sectors_; }
	bool read(const std::uint32_t lba, const std::uint32_t count, void *buffer) override
	{
		if (lba > sectors_ || count > sectors_ - lba) {
			return false;
		}
		memcpy(buffer, image_ + lba * qos::storage::fs::SECTOR_SIZE, count * qos::storage::fs::SECTOR_SIZE);
		return true;
	}
	bool write(const std::uint32_t lba, const std::uint32_t count, const void *buffer) override
	{
		if (lba > sectors_ || count > sectors_ - lba) {
			return false;
		}
		memcpy(image_ + lba * qos::storage::fs::SECTOR_SIZE, buffer, count * qos::storage::fs::SECTOR_SIZE);
		return true;
	}

private:
	std::uint8_t *image_ = nullptr;
	std::uint32_t sectors_ = 0;
};

RamBlocks ram_blocks;	// constant-initialised
// A FAT volume on another disk, FAT16 or FAT32 (Docs/Fat16.md,
// Docs/Fat32.md). If there is one, every path is served from it instead
// of from the QosFs: a test of FAT as QOS's file system (stage 2 still
// loads QKernel, pci, ata and fs from the QosFs on the boot disk).
AtaBlocks fat_blocks;
constinit fat16::Volume fat16_volume;
constinit fat32::Volume fat32_volume;
fat::Volume *fat_volume = nullptr;	// one of the two, or none
// The QosFs on blocks, made by init() (its constructor isn't constexpr:
// nothing runs global constructors in a module)
alignas(qos::storage::QosFs) unsigned char disk_fs_storage[sizeof(qos::storage::QosFs)];
qos::storage::QosFs *disk_fs;	// set by init(), which fails without a disk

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

// "fs: WHAT PATH[ -> TO]: RESULT" on COM1 (debug::log)
void log_call(const std::string_view what, const std::string_view path, const std::string_view to,
	const std::string_view result)
{
	qos::TextLine line;
	line.add("fs: ").add(what).add(" ").add(path);
	if (!to.empty()) {
		line.add(" -> ").add(to);
	}
	debug::log(line.add(": ").add(result).add("\n").view());
}

// Take every waiting event out of the mailbox (nothing uses them yet)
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
bool open_fat_volume(const std::uint32_t disk, const std::uint32_t first_sector, const std::uint32_t sectors)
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
	line.add("fs: files from ").add(opened->kind()).add(" on disk ").add_number(disk);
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
void find_fat_volume(const std::uint32_t boot_disk)
{
	for (std::uint32_t disk = 0; disk < ata::DISKS; ++disk) {
		ata::Table table;
		if (disk == boot_disk || ata::sectors(disk) == 0 || !ata::table(disk, table)) {
			continue;
		}
		if (table.scheme == ata::SCHEME_NONE) {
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
// QKernel); if so, disk_fs is on it from now on. On another disk the root
// table is whatever its sector 3 holds: QosFs only reads it, within bounds.
bool is_boot_disk(const std::uint32_t disk, const std::uint32_t sectors)
{
	blocks.attach(disk, sectors);
	disk_fs = new (disk_fs_storage) qos::storage::QosFs{blocks};
	qos::storage::FileSystem::File kernel;
	return disk_fs->open("QKernel", kernel);
}

std::uint32_t init(const qos::module_api::Environment &environment)
{
	if (environment.ram_disk != nullptr) {
		ram_blocks.attach(environment.ram_disk, environment.ram_disk_sectors);
		disk_fs = new (disk_fs_storage) qos::storage::QosFs{ram_blocks};
		debug::print("fs: files from the boot disk in memory\n");
		return 0;
	}
	for (std::uint32_t i = 0; i < ata::DISKS; ++i) {
		const auto sectors = ata::sectors(i);
		if (sectors != 0 && is_boot_disk(i, sectors)) {
			mailbox = events::new_mailbox();
			if (mailbox == events::NONE
				|| events::subscribe(mailbox, events::find_topic(ata::TOPIC), i) == events::NONE) {
				return 1;
			}
			find_fat_volume(i);
			return 0;
		}
	}
	return 1;	// no disk: nothing to serve
}

// The last part of a path: "bin/ls" -> "ls", "ls" -> "ls"
std::string_view name_of(const std::string_view path)
{
	const auto slash = path.find('/');
	return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// A FAT entry as an fs::Entry. FAT has no "executable": every file is
// (as Linux shows FAT files by default); the program loader checks it.
fs::Entry entry_of(const fat::Found &found)
{
	fs::Entry result{};
	result.type = found.is_directory() ? Type::DIRECTORY : Type::REGULAR;
	result.size = found.is_directory() ? NO_SIZE : found.entry.size;
	result.flags = found.is_directory() ? 0 : EXECUTABLE;
	const auto name = found.name_view();
	result.name_length = name.size();
	memcpy(result.name, name.data(), name.size() < sizeof(result.name) ? name.size() : sizeof(result.name));
	return result;
}

// What path names on the FAT volume, as an fs::Entry
bool fat_status(const std::string_view path, fs::Entry &result)
{
	fat::Found found;
	bool is_root = false;
	if (!fat_volume->lookup(path, found, is_root)) {
		return false;
	}
	if (is_root) {
		result = fs::Entry{};
		result.type = Type::DIRECTORY;
		result.size = NO_SIZE;
		return true;
	}
	result = entry_of(found);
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

// A path under one of the calling program's mount points: the layer that
// answers for it, the path relative to the point, and the program
struct Mounted {
	layers::Layer *layer;
	std::string_view relative;
	std::uint32_t program;
};

// Whether path is under one of the caller's mount points (the mounts of
// programs that ended are forgotten first)
std::optional<Mounted> mounted(const std::string_view path)
{
	mounts::forget_ended();
	const auto program = programs::current();
	const auto found = mounts::find(program, path);
	if (!found) {
		return std::nullopt;
	}
	return Mounted{found->layer, found->relative, program};
}

// An Entry into a program's buffer (which need not be aligned)
void put_entry(const Entry &entry, const std::span<char> out)
{
	memcpy(out.data(), &entry, sizeof(entry));
}

// Entry index of a directory of the disk: its files; the root also lists
// the VDIR table's directories, after its files (QOS directories hang off
// the root only)
bool disk_entry(const std::string_view directory, const std::uint32_t index, Entry &result)
{
	if (fat_volume != nullptr) {
		std::uint32_t cluster;
		fat::Found found;
		if (!fat_directory(directory, cluster) || !fat_volume->entry(cluster, index, found)) {
			return false;
		}
		result = entry_of(found);
		return true;
	}
	std::string_view name;
	std::uint32_t size = 0;
	Type type = Type::REGULAR;
	std::uint32_t flags = 0;
	qos::storage::fs::FileEntry file_entry;
	qos::storage::fs::DirEntry dir_entry;
	const auto table_files = disk_fs->file_count(directory);
	if (index < table_files) {
		if (!disk_fs->file_entry(directory, index, file_entry)) {
			return false;
		}
		name = file_entry.name_view();
		size = file_entry.size;
		flags = (file_entry.attributes & qos::storage::fs::ATTR_EXECUTABLE) != 0 ? EXECUTABLE : 0;
	} else if (directory.empty() && disk_fs->vdir_entry(index - table_files, dir_entry)) {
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

} // namespace fs::detail

bool fs::exists(const std::string_view path)
{
	Entry entry;
	return fs::status(path, entry);
}

// What path names, as an Entry (false if nothing): the root, a directory or
// a file
bool fs::status(const std::string_view path, const std::span<char> out)
{
	if (out.size() != sizeof(Entry)) {
		return false;
	}
	if (const auto mounted = detail::mounted(path)) {
		Entry result{};
		if (!mounted->layer->status(mounted->program, mounted->relative, result)) {
			return false;
		}
		if (mounted->relative.empty()) {	// the mount point: named as the path's last part
			const auto type = result.type;
			result = layers::entry_named(detail::name_of(path), type, NO_SIZE);
		}
		detail::put_entry(result, out);
		return true;
	}
	Entry result{};
	result.size = NO_SIZE;
	if (detail::fat_volume != nullptr) {
		if (!detail::fat_status(path, result)) {
			return false;
		}
	} else if (path.empty()) {
		result.type = Type::DIRECTORY;	// the root
	} else {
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
	}
	if (detail::fat_volume == nullptr) {
		const auto name = detail::name_of(path);
		result.name_length = name.size();
		memcpy(result.name, name.data(), name.size() < sizeof(result.name) ? name.size() : sizeof(result.name));
	}
	memcpy(out.data(), &result, sizeof(result));	// the program's buffer need not be aligned
	return true;
}

std::uint32_t fs::size(const std::string_view path)
{
	if (const auto mounted = detail::mounted(path)) {
		Entry entry;
		return mounted->layer->status(mounted->program, mounted->relative, entry) && entry.type == Type::REGULAR
			? entry.size : NO_SIZE;
	}
	if (detail::fat_volume != nullptr) {
		Entry entry;
		return detail::fat_status(path, entry) && entry.type == Type::REGULAR ? entry.size : NO_SIZE;
	}
	qos::storage::FileSystem::File file;
	return detail::disk_fs->open(path, file) ? file.size : NO_SIZE;
}

std::uint32_t fs::read(const std::string_view path, const std::uint32_t offset, const std::span<char> buffer)
{
	if (const auto mounted = detail::mounted(path)) {
		return mounted->layer->read(mounted->program, mounted->relative, offset, buffer);
	}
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
	if (!detail::disk_fs->open(path, file)
		|| !detail::disk_fs->read(file, offset, buffer.data(), buffer.size(), done)) {
		detail::log_call("read", path, {}, "failed");
		return NO_SIZE;
	}
	qos::TextLine result;
	result.add("fs: read ").add(path).add(": ").add_number(done).add(" bytes read\n");
	debug::log(result.view());
	return done;
}

std::uint32_t fs::write(const std::string_view path, const std::uint32_t offset, const std::span<const char> data)
{
	if (const auto mounted = detail::mounted(path)) {
		return mounted->layer->write(mounted->program, mounted->relative, offset, data);
	}
	if (detail::fat_volume != nullptr) {
		std::uint32_t done = 0;
		return detail::fat_volume->write(path, offset, data.data(), data.size(), done) ? done : NO_SIZE;
	}
	// a line before (the disk commands it causes follow it) and one after
	qos::TextLine request;
	request.add("fs: write ").add(path).add(" at ").add_number(offset).add(", ").add_number(data.size()).add(" bytes\n");
	debug::log(request.view());
	std::uint32_t done = 0;
	const bool ok = detail::disk_fs->write(path, offset, data.data(), data.size(), done);
	detail::take_events();
	qos::TextLine result;
	result.add("fs: write ").add(path).add(ok ? ": " : ": failed after ").add_number(done).add(" bytes written\n");
	debug::log(result.view());
	return ok ? done : NO_SIZE;
}

bool fs::create(const std::string_view path)
{
	if (const auto mounted = detail::mounted(path)) {
		return mounted->layer->create(mounted->program, mounted->relative);
	}
	const bool done = detail::fat_volume != nullptr ? detail::fat_volume->create(path) : detail::disk_fs->create(path);
	detail::log_call("create", path, {}, done ? "done" : "failed");
	return done;
}

bool fs::remove(const std::string_view path)
{
	if (const auto mounted = detail::mounted(path)) {
		return mounted->layer->remove(mounted->program, mounted->relative);
	}
	const bool done = detail::fat_volume != nullptr ? detail::fat_volume->remove(path) : detail::disk_fs->remove(path);
	detail::log_call("remove", path, {}, done ? "done" : "failed");
	return done;
}

// Within one layer, or within the disk; not from one to the other
bool fs::rename(const std::string_view from, const std::string_view to)
{
	const auto mounted_from = detail::mounted(from);
	const auto mounted_to = detail::mounted(to);
	if (mounted_from || mounted_to) {
		return mounted_from && mounted_to && mounted_from->layer == mounted_to->layer
			&& mounted_from->layer->rename(mounted_from->program, mounted_from->relative, mounted_to->relative);
	}
	const bool done = detail::fat_volume != nullptr ? detail::fat_volume->rename(from, to) : detail::disk_fs->rename(from, to);
	detail::log_call("rename", from, to, done ? "done" : "failed");
	return done;
}

// A directory's entries: of a layer under a mount point, else of the disk;
// the root lists the caller's mount points after the disk's entries
bool fs::entry(const std::string_view directory, const std::uint32_t index, const std::span<char> out)
{
	if (out.size() != sizeof(Entry)) {
		return false;
	}
	Entry result{};
	if (const auto mounted = detail::mounted(directory)) {
		if (!mounted->layer->entry(mounted->program, mounted->relative, index, result)) {
			return false;
		}
		detail::put_entry(result, out);
		return true;
	}
	if (detail::disk_entry(directory, index, result)) {
		detail::put_entry(result, out);
		return true;
	}
	if (!directory.empty()) {
		return false;
	}
	std::uint32_t disk_entries = 0;	// past the disk's: how many it has
	while (detail::disk_entry(directory, disk_entries, result)) {
		++disk_entries;
	}
	if (index < disk_entries || !mounts::point_entry(programs::current(), index - disk_entries, result)) {
		return false;
	}
	detail::put_entry(result, out);
	return true;
}

bool fs::mount(const std::string_view point, const std::uint32_t layer)
{
	mounts::forget_ended();
	const bool done = mounts::mount(programs::current(), point, static_cast<Layer>(layer));
	detail::log_call("mount", point, {}, done ? "done" : "refused");
	return done;
}

// Links are only in layers: on the disk nothing is one
std::uint32_t fs::target(const std::string_view path, const std::span<char> out)
{
	const auto mounted = detail::mounted(path);
	return mounted ? mounted->layer->target(mounted->program, mounted->relative, out) : NO_SIZE;
}

bool fs::unmount(const std::string_view point)
{
	mounts::forget_ended();
	const bool done = mounts::unmount(programs::current(), point);
	detail::log_call("unmount", point, {}, done ? "done" : "refused");
	return done;
}

namespace fs::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<fs::exists>("exists"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::span<char>)>(fs::status)>("status"),
	qos::module_api::export_function<fs::size>("size"),
	qos::module_api::export_function<fs::read>("read"),
	qos::module_api::export_function<fs::write>("write"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<char>)>(fs::entry)>("entry"),
	qos::module_api::export_function<fs::create>("create"),
	qos::module_api::export_function<fs::remove>("remove"),
	qos::module_api::export_function<fs::rename>("rename"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t)>(fs::mount)>("mount"),
	qos::module_api::export_function<fs::unmount>("unmount"),
	qos::module_api::export_function<fs::target>("target"),
};

} // namespace fs::detail

QOS_MODULE("fs", fs::detail::EXPORTS, fs::detail::init);
