// The files of the disk (disk.h)
//
// With an ATA disk, fs subscribes to the module ata's events for it
// (ata::TOPIC): a changed partition table or a new volume on it (sbin/fdisk,
// sbin/mkfs) has fs look for the data partition again, if none is mounted
// (take_table_changes, at every export). fs claims what it uses with
// ata::claim (the root's sectors, the mounted volumes), so nothing changes
// them under it.
#include "disk.h"

#include "block_devices.h"
#include "call_log.h"
#include "fat/fat_files.h"
#include "layers/fat_layer.h"
#include "mounts.h"
#include "layers/layer.h"
#include "volume_mounts.h"

#include "qos/spinlock.h"
#include "qos/text_line.h"
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/storage/fs.h"
#include "qos/storage/qos_fs.h"

#include <atomic>
#include <algorithm>
#include <cstdint>
#include <new>
#include <span>
#include <string_view>

namespace fs::disk::detail {

block_devices::AtaBlocks boot_blocks;	// constant-initialised
block_devices::RamBlocks ram_blocks;	// constant-initialised
// The test mode (Docs/Fat32.md): a FAT volume on another disk serving
// every path instead of the QOS file system
constinit fat_files::OpenedVolume test_volume;
fat::Volume *fat_volume = nullptr;	// test_volume's, or none
// The data partition (Docs/PartitionedDisk.md): FAT on the boot disk past
// the QOS file system, mounted at DATA_POINT for every program
constinit fat_files::OpenedVolume data_volume;
constexpr std::string_view DATA_POINT = "data";
bool is_data_mounted = false;
qos::SpinLock data_lock;	// looking for the data partition, after boot
// The QosFs, made by attach()
alignas(qos::storage::QosFs) unsigned char qos_fs_storage[sizeof(qos::storage::QosFs)];
qos::storage::QosFs *qos_fs;

// Where the QOS file system is: on boot_disk (from sector 0), or in memory
ata::Disk boot_disk{};
std::uint32_t boot_disk_sectors = 0;
bool is_in_memory = false;

// fs's mailbox, subscribed to ata::TOPIC for the disk (events::NONE: none)
std::uint32_t mailbox = events::NONE;
// The boot disk's table or a volume on it changed (or events were lost)
// since the data partition was last looked for
std::atomic<bool> has_volume_changes = false;

void take_events()
{
	if (mailbox == events::NONE) {
		return;
	}
	events::Event event{};
	while (events::receive(mailbox, event)) {
		if (event.kind == ata::TABLE_CHANGED || event.kind == ata::VOLUME_WRITTEN || event.kind == events::LOST) {
			has_volume_changes.store(true, std::memory_order_relaxed);
		}
	}
}

// A FAT volume at first_sector of disk, at most sectors long, as the
// test mode's: every path from now on. Only one with QOS's modules (a
// directory mods): QKernel loads them through fs, so no other could serve
// it, and the FAT partitions of other disks are mounted only when named
// (volume_mounts.h).
bool open_fat_volume(const ata::Disk disk, const std::uint32_t first_sector, const std::uint32_t sectors)
{
	Listed modules;
	if (!test_volume.open(disk, first_sector, sectors) || !fat_files::status(*test_volume.volume(), "mods", modules)
		|| modules.type != Type::DIRECTORY) {
		return false;
	}
	fat_volume = test_volume.volume();
	fat_files::print_opened("files from ", disk, *fat_volume);
	static_cast<void>(ata::claim(disk, first_sector, sectors, ata::Use::ROOT));
	return true;
}

// The data partition: the first FAT partition of the boot disk that starts
// past what the QOS file system can reach (its sector numbers are 16 bits)
// and isn't mounted already (etc/mounts.conf, sbin/mount), mounted at
// DATA_POINT for every program; none is fine too
void mount_data_partition(const ata::Disk boot_disk)
{
	ata::Table table;
	if (!ata::table(boot_disk, table) || table.scheme == ata::Scheme::NONE) {
		return;
	}
	for (std::uint32_t index = 0; index < table.count; ++index) {
		ata::Partition partition;
		if (!ata::partition(boot_disk, index, partition) || partition.first_sector <= qos::storage::fs::MAX_SECTOR
			|| partition.first_sector + partition.sectors > 0xFFFFFFFFu) {
			continue;	// within the QOS file system's reach, or past what fs reaches (ata::read)
		}
		if (!volume_mounts::reserve_for_data(boot_disk, partition)) {
			continue;	// mounted elsewhere
		}
		if (!data_volume.open(boot_disk, static_cast<std::uint32_t>(partition.first_sector),
				static_cast<std::uint32_t>(partition.sectors))) {
			volume_mounts::data_failed(boot_disk, partition);
			continue;
		}
		if (mounts::mount_for_everyone(DATA_POINT, layers::fat_layer(*data_volume.volume()))) {
			is_data_mounted = true;
			static_cast<void>(ata::claim(boot_disk, static_cast<std::uint32_t>(partition.first_sector),
				static_cast<std::uint32_t>(partition.sectors), ata::Use::MOUNTED));
			volume_mounts::data_mounted(boot_disk, partition,
				data_volume.volume()->kind() == "FAT16" ? VolumeKind::FAT16 : VolumeKind::FAT32);
			fat_files::print_opened("data: ", boot_disk, *data_volume.volume());
		} else {
			volume_mounts::data_failed(boot_disk, partition);
		}
		return;
	}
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

// Everything written to the boot disk on its medium (QosFs::Flush)
bool flush_boot_disk()
{
	return ata::flush(boot_disk);
}

// No file of the QOS format reaches this: offsets are 32 bits there
constexpr std::uint32_t PAST_EVERY_END = 0xFFFFFFFF;

bool qos_fs_status(const std::string_view path, Listed &result)
{
	qos::storage::FileSystem::File file;
	if (!path.empty() && qos_fs->open(path, file)) {	// "": the root
		result = layers::entry_named(layers::name_of(path), Type::REGULAR, file.size);
		result.flags = (file.executable ? EXECUTABLE : 0) | (file.core ? CORE : 0) | (file.module ? MODULE : 0);
		result.clearance = file.clearance;
	} else if (path.empty() || qos_fs->is_directory(path)) {
		result = layers::entry_named(layers::name_of(path), Type::DIRECTORY, NO_SIZE);
		result.clearance = qos::storage::fs::CLEARANCE_USERS;
	} else {
		return false;
	}
	return true;
}

bool qos_fs_entry(const std::string_view directory, const std::uint32_t index, Listed &result)
{
	std::string_view name;
	std::uint64_t size = 0;
	Type type = Type::REGULAR;
	std::uint32_t flags = 0;
	std::uint32_t clearance = qos::storage::fs::CLEARANCE_USERS;	// a directory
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
		flags |= file_entry.attributes == qos::storage::fs::ATTR_CORE ? CORE : 0;
		flags |= (file_entry.attributes & qos::storage::fs::ATTR_MODULE) != 0 ? MODULE : 0;
		clearance = file_entry.clearance;
	} else if (directory.empty() && qos_fs->vdir_entry(index - table_files, dir_entry)) {
		name = dir_entry.name_view();
		size = NO_SIZE;
		type = Type::DIRECTORY;
	} else {
		return false;
	}
	result = layers::entry_named(name, type, size);
	result.flags = flags;
	result.clearance = clearance;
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
		detail::is_in_memory = true;
		detail::boot_disk_sectors = environment.ram_disk_sectors;
		debug::print("fs: files from the boot disk in memory\n");
		return true;
	}
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		const auto disk = static_cast<ata::Disk>(number);
		const auto sectors = ata::sectors(disk);
		if (sectors != 0 && detail::is_boot_disk(disk, sectors)) {
			detail::boot_disk = disk;
			detail::boot_disk_sectors = sectors;
			constexpr std::uint32_t QOS_REACH = qos::storage::fs::MAX_SECTOR + 1;
			static_cast<void>(ata::claim(disk, 0, sectors < QOS_REACH ? sectors : QOS_REACH, ata::Use::ROOT));
			detail::mailbox = events::new_mailbox();
			if (detail::mailbox == events::NONE
				|| events::subscribe(detail::mailbox, events::find_topic(ata::TOPIC), number) == events::NONE) {
				return false;
			}
			detail::mount_data_partition(disk);
			detail::find_fat_volume(disk);
			return true;
		}
	}
	return false;	// no disk: nothing to serve
}

void take_table_changes()
{
	detail::take_events();
	if (detail::is_data_mounted || !detail::has_volume_changes.exchange(false, std::memory_order_relaxed)) {
		return;
	}
	const qos::SpinLock::Hold hold{detail::data_lock};
	if (!detail::is_data_mounted) {
		detail::mount_data_partition(detail::boot_disk);
	}
}

Root root()
{
	constexpr std::uint32_t QOS_REACH = qos::storage::fs::MAX_SECTOR + 1;	// sector numbers are 16 bits
	if (detail::fat_volume != nullptr) {
		return Root{RootKind::FAT_DISK, static_cast<std::uint32_t>(detail::test_volume.disk()),
			detail::fat_volume->first_sector(), detail::test_volume.sectors()};
	}
	const auto sectors = detail::boot_disk_sectors < QOS_REACH ? detail::boot_disk_sectors : QOS_REACH;
	if (detail::is_in_memory) {
		return Root{RootKind::QOS_MEMORY, 0, 0, sectors};
	}
	return Root{RootKind::QOS_DISK, static_cast<std::uint32_t>(detail::boot_disk), 0, sectors};
}

bool root_sectors(const std::uint32_t lba, const std::span<char> out)
{
	constexpr std::uint32_t SECTOR = qos::storage::fs::SECTOR_SIZE;
	const auto where = disk::root();
	const auto count = static_cast<std::uint32_t>(out.size() / SECTOR);
	if (where.kind == RootKind::FAT_DISK || out.size() % SECTOR != 0 || lba > where.sectors
		|| count > where.sectors - lba) {
		return false;
	}
	if (detail::is_in_memory) {
		return detail::ram_blocks.read(lba, count, out.data());
	}
	return ata::read(detail::boot_disk, lba, count, std::as_writable_bytes(out));
}

KernelReplacement replace_kernel(const std::span<const char> image)
{
	using Replacement = qos::storage::QosFs::CoreReplacement;
	if (detail::fat_volume != nullptr) {
		return KernelReplacement::NOT_QOS_ROOT;
	}
	if (detail::is_in_memory) {
		return KernelReplacement::IN_MEMORY;
	}
	if (image.empty() || image.size() > KERNEL_MAX_SIZE) {
		return KernelReplacement::TOO_BIG;
	}
	const auto replaced = detail::qos_fs->replace_core("QKernel", image.data(), static_cast<std::uint32_t>(image.size()),
		detail::flush_boot_disk);
	detail::take_events();
	call_log::call("replace_kernel", "QKernel", {}, replaced == Replacement::REPLACED ? "done" : "failed");
	switch (replaced) {
	case Replacement::REPLACED: return KernelReplacement::REPLACED;
	case Replacement::NOT_A_CORE_FILE: return KernelReplacement::NO_KERNEL;
	case Replacement::NO_ROOM: return KernelReplacement::NO_ROOM;
	case Replacement::NOT_WRITTEN: return KernelReplacement::NOT_WRITTEN;
	case Replacement::READS_BACK_DIFFERENTLY: return KernelReplacement::READS_BACK_DIFFERENTLY;
	case Replacement::SWITCH_FAILED: return KernelReplacement::SWITCH_FAILED;
	}
	return KernelReplacement::SWITCH_FAILED;
}

bool space(Space &space)
{
	if (detail::fat_volume != nullptr) {
		return fat_files::space(*detail::fat_volume, space);
	}
	std::uint32_t free = 0;
	if (!detail::qos_fs->free_sectors(free)) {
		return false;
	}
	space = Space{VolumeKind::QOS, qos::storage::fs::SECTOR_SIZE, detail::qos_fs->sector_count(), free};
	return true;
}

bool status(const std::string_view path, Listed &result)
{
	return detail::fat_volume != nullptr ? fat_files::status(*detail::fat_volume, path, result)
		: detail::qos_fs_status(path, result);
}

std::uint64_t size(const std::string_view path)
{
	Listed entry;
	return disk::status(path, entry) && entry.type == Type::REGULAR ? entry.size : NO_SIZE;
}

std::uint32_t read(const std::string_view path, const std::uint64_t offset, const std::span<char> buffer)
{
	std::uint32_t done = 0;
	if (detail::fat_volume != nullptr) {
		return fat_files::read(*detail::fat_volume, path, offset, buffer);
	}
	// a line before (the disk commands it causes follow it) and one after
	qos::TextLine request;
	request.add("fs: read ").add(path).add(" at ").add_number(offset).add(", ").add_number(buffer.size()).add(" bytes\n");
	debug::log(request.view());
	const auto from = static_cast<std::uint32_t>(std::min<std::uint64_t>(offset, detail::PAST_EVERY_END));
	qos::storage::FileSystem::File file;
	if (!detail::qos_fs->open(path, file) || !detail::qos_fs->read(file, from, buffer.data(), buffer.size(), done)) {
		call_log::call("read", path, {}, "failed");
		return FAILED;
	}
	qos::TextLine result;
	result.add("fs: read ").add(path).add(": ").add_number(done).add(" bytes read\n");
	debug::log(result.view());
	return done;
}

std::uint32_t write(const std::string_view path, const std::uint64_t offset, const std::span<const char> data)
{
	std::uint32_t done = 0;
	if (detail::fat_volume != nullptr) {
		return fat_files::write(*detail::fat_volume, path, offset, data);
	}
	// a line before (the disk commands it causes follow it) and one after
	qos::TextLine request;
	request.add("fs: write ").add(path).add(" at ").add_number(offset).add(", ").add_number(data.size()).add(" bytes\n");
	debug::log(request.view());
	const bool ok = offset < detail::PAST_EVERY_END
		&& detail::qos_fs->write(path, static_cast<std::uint32_t>(offset), data.data(), data.size(), done);
	detail::take_events();
	qos::TextLine result;
	result.add("fs: write ").add(path).add(ok ? ": " : ": failed after ").add_number(done).add(" bytes written\n");
	debug::log(result.view());
	return ok ? done : FAILED;
}

bool create(const std::string_view path, const std::uint32_t clearance)
{
	const bool done = detail::fat_volume != nullptr ? detail::fat_volume->create(path)
		: detail::qos_fs->create(path, static_cast<std::uint8_t>(clearance));
	call_log::call("create", path, {}, done ? "done" : "failed");
	return done;
}

bool make_directory(const std::string_view path)
{
	const bool done = detail::fat_volume != nullptr ? detail::fat_volume->make_directory(path)
		: detail::qos_fs->make_directory(path);
	call_log::call("make_directory", path, {}, done ? "done" : "failed");
	return done;
}

bool truncate(const std::string_view path, const std::uint64_t size)
{
	const bool done = detail::fat_volume != nullptr ? fat_files::truncate(*detail::fat_volume, path, size)
		: size < detail::PAST_EVERY_END && detail::qos_fs->truncate(path, static_cast<std::uint32_t>(size));
	call_log::call("truncate", path, {}, done ? "done" : "failed");
	return done;
}

bool remove(const std::string_view path)
{
	// FAT removes an empty directory as well (rmdir); QOS's own volume only
	// files (its QosFs::remove would take a directory's entry out with what
	// is in it)
	Listed found;
	const bool is_directory_on_qos = detail::fat_volume == nullptr && status(path, found) && found.type == Type::DIRECTORY;
	const bool done = detail::fat_volume != nullptr ? detail::fat_volume->remove(path)
		: !is_directory_on_qos && detail::qos_fs->remove(path);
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
	Listed entry;
	if (!disk::status(path, entry) || entry.type != Type::REGULAR) {
		return false;
	}
	if (detail::fat_volume != nullptr) {
		return fat_files::set_flags(*detail::fat_volume, path, flags);
	}
	const std::uint8_t attributes = ((flags & EXECUTABLE) != 0 ? qos::storage::fs::ATTR_EXECUTABLE : 0)
		| ((flags & MODULE) != 0 ? qos::storage::fs::ATTR_MODULE : 0);
	const bool done = detail::qos_fs->set_flags(path, attributes);
	call_log::call("set flags", path, {}, done ? "done" : "failed");
	return done;
}

bool entry(const std::string_view directory, const std::uint32_t index, Listed &result)
{
	return detail::fat_volume != nullptr ? fat_files::entry(*detail::fat_volume, directory, index, result)
		: detail::qos_fs_entry(directory, index, result);
}

} // namespace fs::disk
