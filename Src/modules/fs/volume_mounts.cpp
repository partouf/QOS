// The volumes of partitions mounted for every program (volume_mounts.h)
//
// The list holds a partition from the moment a mount of it starts (it is
// then not ready): opening the volume reads the disk, which isn't done
// under the list's lock, and nobody else can mount the same sectors
// meanwhile.
#include "volume_mounts.h"

#include "disk.h"
#include "listed.h"
#include "mount_lines.h"
#include "mounts.h"
#include "opened_volumes.h"

#include "qos/config_file.h"
#include "qos/config_reader.h"
#include "qos/spinlock.h"
#include "qos/text_line.h"
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::volume_mounts::detail {

static_assert(mount_lines::NAME_LIMIT == mounts::POINT_LIMIT);

struct Volume {
	std::string point;
	std::string id;			// as mount_lines::text_of writes it
	VolumeOrigin origin = VolumeOrigin::COMMAND;
	bool is_read_only = false;
	bool is_ready = false;		// mounted; false while being mounted or unmounted
	ata::Disk disk{};
	std::uint32_t number = 0;	// ata::Partition::number
	std::uint32_t first_sector = 0;
	std::uint32_t sectors = 0;
	VolumeKind kind = VolumeKind::FAT32;
	// Not for the data partition (disk.cpp has its volume and layer)
	std::unique_ptr<opened_volumes::OpenedVolume> opened;
	std::atomic<std::uint32_t> users{0};	// calls in its layer (mounts::InUse)
};

constinit qos::SpinLock list_lock;
std::vector<std::unique_ptr<Volume>> *volumes = nullptr;	// made by start(): no global constructors

// A partition found by its id
struct Located {
	ata::Disk disk;
	ata::Partition partition;
	MountResult result;	// DONE: found
};

bool is_same_guid(const std::uint8_t (&a)[16], const std::array<std::uint8_t, 16> &b)
{
	return std::equal(std::begin(a), std::end(a), b.begin());
}

// The partition with that number on disk
bool numbered(const ata::Disk disk, const std::uint32_t number, ata::Partition &found)
{
	ata::Table table;
	if (!ata::table(disk, table)) {
		return false;
	}
	for (std::uint32_t index = 0; index < table.count; ++index) {
		if (ata::partition(disk, index, found) && found.number == number) {
			return true;
		}
	}
	return false;
}

Located locate(const mount_lines::PartitionId &id)
{
	Located located{ata::Disk{}, ata::Partition{}, MountResult::NO_SUCH_PARTITION};
	if (id.finding == mount_lines::Finding::DISK_NUMBER) {
		if (id.disk < ata::DISKS && numbered(static_cast<ata::Disk>(id.disk), id.number, located.partition)) {
			located.disk = static_cast<ata::Disk>(id.disk);
			located.result = MountResult::DONE;
		}
		return located;
	}
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		const auto disk = static_cast<ata::Disk>(number);
		ata::Table table;
		if (!ata::table(disk, table)) {
			continue;
		}
		if (id.finding == mount_lines::Finding::MBR_SIGNATURE) {
			ata::Partition partition;
			if (table.scheme == ata::Scheme::MBR && table.disk_signature == id.signature
				&& numbered(disk, id.number, partition)) {
				if (located.result == MountResult::DONE) {
					located.result = MountResult::AMBIGUOUS;
					return located;
				}
				located = Located{disk, partition, MountResult::DONE};
			}
			continue;
		}
		for (std::uint32_t index = 0; table.scheme == ata::Scheme::GPT && index < table.count; ++index) {
			ata::Partition partition;
			if (ata::partition(disk, index, partition) && is_same_guid(partition.unique_guid, id.guid)) {
				return Located{disk, partition, MountResult::DONE};	// unique by definition
			}
		}
	}
	return located;
}

bool overlaps(const Volume &volume, const ata::Disk disk, const std::uint64_t first_sector, const std::uint64_t sectors)
{
	return volume.disk == disk && first_sector < std::uint64_t{volume.first_sector} + volume.sectors
		&& volume.first_sector < first_sector + sectors;
}

// The volume put on the list, not ready; ALREADY_MOUNTED or NAME_TAKEN if
// it can't be
MountResult add(std::unique_ptr<Volume> volume)
{
	const qos::SpinLock::Hold hold{list_lock};
	for (const auto &listed : *volumes) {
		if (overlaps(*listed, volume->disk, volume->first_sector, volume->sectors)) {
			return MountResult::ALREADY_MOUNTED;
		}
		if (listed->point == volume->point) {
			return MountResult::NAME_TAKEN;
		}
	}
	volumes->push_back(std::move(volume));
	return MountResult::DONE;
}

// The list's volume of that partition (list_lock held); nullptr if none
Volume *of_partition(const ata::Disk disk, const std::uint32_t first_sector)
{
	for (const auto &listed : *volumes) {
		if (listed->disk == disk && listed->first_sector == first_sector) {
			return listed.get();
		}
	}
	return nullptr;
}

// The volume taken off the list (and so deleted)
void drop(const Volume &volume)
{
	std::unique_ptr<Volume> dropped;
	{
		const qos::SpinLock::Hold hold{list_lock};
		for (auto listed = volumes->begin(); listed != volumes->end(); ++listed) {
			if (listed->get() == &volume) {
				dropped = std::move(*listed);
				volumes->erase(listed);
				break;
			}
		}
	}
}

// Whether the root's file system lies in sectors first_sector.. of disk
bool holds_root(const ata::Disk disk, const std::uint64_t first_sector, const std::uint64_t sectors)
{
	const auto root = disk::root();
	return root.kind != RootKind::QOS_MEMORY && root.disk == static_cast<std::uint32_t>(disk)
		&& first_sector < std::uint64_t{root.first_sector} + root.sectors && root.first_sector < first_sector + sectors;
}

// The mounted volume with that index, for a call into it (users counts it:
// an unmount waits); nullptr past the last (list_lock held)
Volume *use(const std::uint32_t index)
{
	std::uint32_t seen = 0;
	for (const auto &listed : *volumes) {
		if (listed->is_ready && listed->opened != nullptr && seen++ == index) {
			listed->users.fetch_add(1, std::memory_order_acquire);
			return listed.get();
		}
	}
	return nullptr;
}

// uptime::in_background, so nothing that is taken is waited for
void commit_late(std::uintptr_t)
{
	for (std::uint32_t index = 0;; ++index) {
		if (!list_lock.try_lock()) {
			return;
		}
		auto *const volume = use(index);
		list_lock.unlock();
		if (volume == nullptr) {
			return;
		}
		volume->opened->commit_late();
		volume->users.fetch_sub(1, std::memory_order_release);
	}
}

} // namespace fs::volume_mounts::detail

namespace fs::volume_mounts {

void start()
{
	detail::volumes = new std::vector<std::unique_ptr<detail::Volume>>;
}

bool reserve_for_data(const ata::Disk disk, const ata::Partition &partition)
{
	auto volume = std::make_unique<detail::Volume>();
	volume->point = "data";
	volume->id = mount_lines::text_of(mount_lines::PartitionId{mount_lines::Finding::DISK_NUMBER, {}, 0,
		static_cast<std::uint32_t>(disk), partition.number});
	volume->origin = VolumeOrigin::DATA;
	volume->disk = disk;
	volume->number = partition.number;
	volume->first_sector = static_cast<std::uint32_t>(partition.first_sector);
	volume->sectors = static_cast<std::uint32_t>(partition.sectors);
	return detail::add(std::move(volume)) == MountResult::DONE;
}

void data_mounted(const ata::Disk disk, const ata::Partition &partition, const VolumeKind kind)
{
	const qos::SpinLock::Hold hold{detail::list_lock};
	if (auto *const volume = detail::of_partition(disk, static_cast<std::uint32_t>(partition.first_sector))) {
		volume->kind = kind;
		volume->is_ready = true;
	}
}

void data_failed(const ata::Disk disk, const ata::Partition &partition)
{
	const detail::Volume *volume = nullptr;
	{
		const qos::SpinLock::Hold hold{detail::list_lock};
		volume = detail::of_partition(disk, static_cast<std::uint32_t>(partition.first_sector));
	}
	if (volume != nullptr) {
		detail::drop(*volume);
	}
}

MountResult mount(const mount_lines::Request &request, const VolumeOrigin origin)
{
	Listed root_entry;
	if (!mount_lines::is_good_name(request.point)) {
		return MountResult::BAD_LINE;
	}
	if (disk::status(request.point, root_entry)) {
		return MountResult::NAME_TAKEN;
	}
	const auto located = detail::locate(request.partition);
	if (located.result != MountResult::DONE) {
		return located.result;
	}
	const auto &partition = located.partition;
	if (partition.first_sector + partition.sectors > 0xFFFFFFFFu) {
		return MountResult::BEYOND_REACH;
	}
	if (detail::holds_root(located.disk, partition.first_sector, partition.sectors)) {
		return MountResult::HOLDS_ROOT;
	}
	auto made = std::unique_ptr<detail::Volume>{new (std::nothrow) detail::Volume};
	if (made == nullptr) {
		return MountResult::NO_MEMORY;
	}
	auto &volume = *made;
	volume.point = request.point;
	volume.id = mount_lines::text_of(request.partition);
	volume.origin = origin;
	volume.disk = located.disk;
	volume.number = partition.number;
	volume.first_sector = static_cast<std::uint32_t>(partition.first_sector);
	volume.sectors = static_cast<std::uint32_t>(partition.sectors);
	if (const auto added = detail::add(std::move(made)); added != MountResult::DONE) {
		return added;
	}
	// On the list from here: taken off again if it can't be mounted
	if (!ata::claim(volume.disk, volume.first_sector, volume.sectors, ata::Use::MOUNTED)) {
		detail::drop(volume);
		return MountResult::NO_SUCH_PARTITION;
	}
	auto opening = opened_volumes::open(volume.disk, volume.first_sector, volume.sectors, volume.point, request.is_read_only);
	if (opening.result != MountResult::DONE) {
		static_cast<void>(ata::release(volume.disk, volume.first_sector, volume.sectors));
		detail::drop(volume);
		return opening.result;
	}
	volume.opened = std::move(opening.volume);
	volume.kind = volume.opened->kind();
	volume.is_read_only = volume.opened->is_read_only();
	if (!mounts::mount_for_everyone(volume.point, volume.opened->layer(), &volume.users)) {
		static_cast<void>(ata::release(volume.disk, volume.first_sector, volume.sectors));
		detail::drop(volume);
		return MountResult::NAME_TAKEN;
	}
	{
		const qos::SpinLock::Hold hold{detail::list_lock};
		volume.is_ready = true;
	}
	std::string purpose = volume.point;
	purpose += volume.is_read_only ? " (read-only): " : ": ";
	volume.opened->print(purpose);
	return MountResult::DONE;
}

MountResult unmount(const std::string_view point)
{
	detail::Volume *found = nullptr;
	{
		const qos::SpinLock::Hold hold{detail::list_lock};
		for (const auto &listed : *detail::volumes) {
			if (listed->point == point && listed->is_ready) {
				if (listed->origin == VolumeOrigin::DATA) {
					return MountResult::STAYS;
				}
				found = listed.get();
				found->is_ready = false;	// a second unmount finds nothing
				break;
			}
		}
	}
	if (found == nullptr) {
		Listed entry;
		return mounts::find(programs::NONE, point) && !disk::status(point, entry) ? MountResult::STAYS
			: MountResult::NOT_MOUNTED;
	}
	auto &volume = *found;
	static_cast<void>(mounts::unmount_for_everyone(volume.point, volume.opened->layer()));
	const bool is_whole = volume.opened->close();
	static_cast<void>(ata::flush(volume.disk));	// FAT's writes: they are in ata's cache at most
	static_cast<void>(ata::release(volume.disk, volume.first_sector, volume.sectors));
	qos::TextLine line;
	debug::print(line.add("fs: ").add(volume.point).add(is_whole ? " unmounted\n" : " unmounted, but the disk failed: check it\n").view());
	detail::drop(volume);
	return MountResult::DONE;
}

bool start_committing()
{
	return uptime::in_background(&detail::commit_late, 0);
}

bool commit_all()
{
	bool all_done = true;
	for (std::uint32_t index = 0;; ++index) {
		detail::Volume *volume = nullptr;
		{
			const qos::SpinLock::Hold hold{detail::list_lock};
			volume = detail::use(index);
		}
		if (volume == nullptr) {
			return all_done;
		}
		all_done = volume->opened->commit() && all_done;
		volume->users.fetch_sub(1, std::memory_order_release);
	}
}

void mount_configured()
{
	Entry file;
	if (!fs::status(MOUNTS_FILE, file)) {
		return;
	}
	if (file.clearance > programs::CLEARANCE_DAEMONS) {
		qos::TextLine line;
		debug::print(line.add("fs: ").add(MOUNTS_FILE).add(" ignored: it requires clearance ").add_number(file.clearance)
			.add(", 2 or lower is needed\n").view());
		return;
	}
	const auto text = qos::config::load(MOUNTS_FILE);
	if (!text) {
		return;
	}
	qos::config::Reader lines{*text};
	while (lines.next_line()) {
		const auto line = lines.line();
		const auto request = mount_lines::request_of(lines);
		if (!request) {
			continue;
		}
		const auto result = mount(*request, VolumeOrigin::CONFIG);
		if (result != MountResult::DONE) {
			std::string problem{request->point};
			problem += ": ";
			problem += text_of(result);
			problem += " (";
			problem += mount_lines::text_of(request->partition);
			problem += ')';
			lines.refuse_line(line, std::move(problem));
		}
	}
	qos::config::print_problems(MOUNTS_FILE, lines.problems());
}

bool listed(const std::uint32_t index, MountedVolume &volume, const std::span<char> name, const std::span<char> id)
{
	const qos::SpinLock::Hold hold{detail::list_lock};
	std::uint32_t seen = 0;
	for (const auto &listed : *detail::volumes) {
		if (!listed->is_ready || seen++ != index) {
			continue;
		}
		volume = MountedVolume{listed->first_sector, listed->sectors, static_cast<std::uint32_t>(listed->disk),
			listed->number, listed->origin, listed->kind, listed->is_read_only ? VOLUME_READ_ONLY : 0u,
			static_cast<std::uint32_t>(listed->point.size()), static_cast<std::uint32_t>(listed->id.size()), 0};
		std::copy_n(listed->point.begin(), std::min(name.size(), listed->point.size()), name.begin());
		std::copy_n(listed->id.begin(), std::min(id.size(), listed->id.size()), id.begin());
		return true;
	}
	return false;
}

std::string_view text_of(const MountResult result)
{
	switch (result) {
	case MountResult::DONE: return "mounted";
	case MountResult::BAD_LINE: return "not a name and a partition";
	case MountResult::NAME_TAKEN: return "the name is taken";
	case MountResult::NO_SUCH_PARTITION: return "no such partition";
	case MountResult::AMBIGUOUS: return "several disks have that signature";
	case MountResult::BEYOND_REACH: return "it ends past sector 2^32 - 1, beyond fs's reach";
	case MountResult::HOLDS_ROOT: return "it holds the root's file system";
	case MountResult::ALREADY_MOUNTED: return "it is mounted already";
	case MountResult::NO_FILE_SYSTEM: return "no FAT16, FAT32 or ext4 volume on it";
	case MountResult::NOT_MOUNTED: return "nothing is mounted there";
	case MountResult::STAYS: return "it can't be unmounted";
	case MountResult::NO_MEMORY: return "no memory for it";
	case MountResult::NOT_SUPPORTED: return "an ext2, ext3 or ext4 volume with features fs doesn't know";
	case MountResult::NEEDS_RECOVERY: return "an ext4 volume that wasn't unmounted: its journal must be replayed first";
	case MountResult::DAMAGED: return "a damaged ext4 volume";
	}
	return "?";
}

} // namespace fs::volume_mounts
