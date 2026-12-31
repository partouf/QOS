// The module ata's disks (disks.h)
//
// Disks 0-3 are the four IDE positions (IdeDrive: the legacy ports), the
// ones after them the SATA disks on AHCI ports (AhciPort), in the order
// pci lists the controllers, then those other modules add. Every disk is a Drive (drive.h).
#include "disks.h"

#include "added_drive.h"
#include "ahci_controller.h"
#include "block_cache.h"
#include "ide_drive.h"
#include "partition_map.h"

#include "qos/memory.h"
#include "qos/text_line.h"
#include "qos/storage/ata_disk.h"
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/modules/uptime.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace ata::disks::detail {

// The partition table reader's schemes as the interface's (table() converts)
static_assert(static_cast<std::uint32_t>(qos::storage::partition_table::Scheme::NONE) == static_cast<std::uint32_t>(ata::Scheme::NONE));
static_assert(static_cast<std::uint32_t>(qos::storage::partition_table::Scheme::MBR) == static_cast<std::uint32_t>(ata::Scheme::MBR));
static_assert(static_cast<std::uint32_t>(qos::storage::partition_table::Scheme::GPT) == static_cast<std::uint32_t>(ata::Scheme::GPT));

constexpr std::uint32_t IDE_DISKS = ata::FIRST_AHCI_DISK;
static_assert(IDE_DISKS < ata::DISKS);

// Constant-initialised (the constructors are constexpr): .data. An IDE
// channel's master and slave share its lock.
qos::SpinLock ide_channel_locks[2];
qos::storage::AtaDisk ide_disks[IDE_DISKS] = {
	{qos::storage::AtaDisk::PRIMARY, false},
	{qos::storage::AtaDisk::PRIMARY, true},
	{qos::storage::AtaDisk::SECONDARY, false},
	{qos::storage::AtaDisk::SECONDARY, true},
};
qos::storage::IdeDrive ide_drives[IDE_DISKS] = {
	{ide_disks[0], ide_channel_locks[0]},
	{ide_disks[1], ide_channel_locks[0]},
	{ide_disks[2], ide_channel_locks[1]},
	{ide_disks[3], ide_channel_locks[1]},
};

qos::storage::Drive *drives[ata::DISKS];	// nullptr: no disk at that number
constinit qos::storage::BlockCache cache;	// zero: .bss
constinit qos::storage::PartitionMap partitions;
qos::SpinLock adding_lock;	// a free number found and taken

// The exports' Table and Partition carry the reader's values
namespace partition_table = qos::storage::partition_table;
static_assert(ata::GPT_FROM_BACKUP == partition_table::GPT_FROM_BACKUP
	&& ata::GPT_BACKUP_BAD == partition_table::GPT_BACKUP_BAD && ata::GPT_INVALID == partition_table::GPT_INVALID
	&& ata::HYBRID_MBR == partition_table::HYBRID_MBR && ata::ENTRIES_SKIPPED == partition_table::ENTRIES_SKIPPED
	&& ata::EBR_CHAIN_BROKEN == partition_table::EBR_CHAIN_BROKEN && ata::TRUNCATED == partition_table::TRUNCATED);
static_assert(ata::PARTITION_ACTIVE == partition_table::ACTIVE && ata::PARTITION_LOGICAL == partition_table::LOGICAL);
static_assert(sizeof(ata::Partition::name) == partition_table::NAME_LENGTH);
std::uint32_t topic;	// ata::TOPIC, from init()
// The boot disk is in memory (memdisk): the machine's disks are found and
// read (what a machine has: lspci, partitions, smartctl), written only
// once allow_writes() lifted that for one (an installer)
bool is_read_only = false;
bool is_allowed[ata::DISKS];

// Writes are flushed together, at most FLUSH_DELAY_MS after the first one
// since the last flush (Docs/Modules.md, ata): a file system that writes a
// sector per call then costs a write and a FLUSH CACHE a second, not
// several per call (a disk rewriting the same sector with a flush every
// few milliseconds lost the sectors around it: an OCZ Vertex Plus)
constexpr std::uint32_t FLUSH_DELAY_MS = 1000;

struct Unflushed {
	bool is_unflushed;
	std::uint32_t since;	// uptime::milliseconds() of the first unflushed write
};
Unflushed unflushed[ata::DISKS];
qos::SpinLock unflushed_lock;

// Disk number has writes to flush, since since (an earlier mark stays)
void mark_unflushed(const std::uint32_t number, const std::uint32_t since)
{
	const qos::SpinLock::Hold hold{unflushed_lock};
	if (!unflushed[number].is_unflushed) {
		unflushed[number] = Unflushed{true, since};
	}
}

// Whether disk number has writes to flush (then the mark is taken away,
// for the caller to flush); only one unflushed for at_least_ms
bool take_unflushed(const std::uint32_t number, const std::uint32_t at_least_ms, std::uint32_t &since)
{
	const qos::SpinLock::Hold hold{unflushed_lock};
	auto &entry = unflushed[number];
	if (!entry.is_unflushed || uptime::milliseconds() - entry.since < at_least_ms) {
		return false;
	}
	since = entry.since;
	entry.is_unflushed = false;
	return true;
}

// uptime::in_background: every disk unflushed for FLUSH_DELAY_MS flushed;
// one whose command lock is taken, or that fails, at the next tick
void flush_late_writes(std::uintptr_t)
{
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		std::uint32_t since;
		if (drives[number] == nullptr || !take_unflushed(number, FLUSH_DELAY_MS, since)) {
			continue;
		}
		const auto done = cache.flush_if_free(*drives[number]);
		if (!done.has_value() || !*done) {
			mark_unflushed(number, since);
		}
	}
}

// A disk's number, the index of the tables
std::uint32_t number_of(const Disk disk)
{
	return static_cast<std::uint32_t>(disk);
}

// The disk; nullptr if there is none
qos::storage::Drive *drive(const Disk disk)
{
	return number_of(disk) < ata::DISKS ? drives[number_of(disk)] : nullptr;
}

// The disk if it may be written; nullptr if there is none or it may not
qos::storage::Drive *writable_drive(const Disk disk)
{
	auto *found = drive(disk);
	return found != nullptr && found->is_writable() && (!is_read_only || is_allowed[number_of(disk)]) ? found : nullptr;
}

void find_disks()
{
	for (std::uint32_t i = 0; i < IDE_DISKS; ++i) {
		if (ide_drives[i].probe()) {
			drives[i] = &ide_drives[i];
		}
	}
	qos::storage::AhciPort *ahci_ports[ata::DISKS - IDE_DISKS];
	const auto found = qos::storage::ahci::find_disks(ahci_ports, ata::DISKS - IDE_DISKS);
	for (std::uint32_t i = 0; i < found; ++i) {
		drives[IDE_DISKS + i] = ahci_ports[i];
	}
}

// Whether sectors lba..lba + count - 1 of the partition lie within it
bool fits(const partition_table::Partition &partition, const std::uint64_t lba, const std::uint32_t count)
{
	return lba < partition.sectors && count <= partition.sectors - lba;
}

// A Partition of the exports from the reader's
ata::Partition exported(const partition_table::Partition &found)
{
	ata::Partition partition{};
	partition.first_sector = found.first_sector;
	partition.sectors = found.sectors;
	partition.attributes = found.attributes;
	memcpy(partition.type_guid, found.type_guid, sizeof(partition.type_guid));
	memcpy(partition.unique_guid, found.unique_guid, sizeof(partition.unique_guid));
	partition.number = found.number;
	partition.mbr_type = found.mbr_type;
	partition.flags = found.flags;
	partition.name_length = found.name_length;
	memcpy(partition.name, found.name, sizeof(partition.name));
	return partition;
}

} // namespace ata::disks::detail

namespace ata::disks {

bool start(const qos::module_api::Environment &environment)
{
	namespace detail = ata::disks::detail;
	detail::topic = events::create_topic(ata::TOPIC, events::MODULES_ONLY | events::MERGE);
	if (detail::topic == events::NONE || !detail::cache.init()) {
		return false;
	}
	detail::is_read_only = environment.ram_disk != nullptr;
	detail::find_disks();
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		if (detail::drives[number] != nullptr) {
			detail::partitions.read(number, *detail::drives[number], detail::cache);
		}
	}
	return uptime::in_background(&detail::flush_late_writes, 0);	// no disks is fine too
}

bool add(const AddedDisk &disk)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::adding_lock};
	for (std::uint32_t number = detail::IDE_DISKS; number < ata::DISKS; ++number) {
		if (detail::drives[number] != nullptr) {
			continue;
		}
		auto *const added = new qos::storage::AddedDrive{disk};
		detail::partitions.read(number, *added, detail::cache);
		detail::drives[number] = added;
		return true;
	}
	return false;
}

std::uint64_t sectors(const Disk disk)
{
	const auto *found = detail::drive(disk);
	return found != nullptr ? found->sectors() : 0;
}

std::uint32_t block_sectors(const Disk disk)
{
	const auto *found = detail::drive(disk);
	return found != nullptr ? found->block_sectors() : 0;
}

std::string_view model(const Disk disk)
{
	const auto *found = detail::drive(disk);
	return found != nullptr ? found->model() : std::string_view{};
}

bool read(const Disk disk, const std::uint64_t lba, const std::uint32_t count, const std::span<std::byte> buffer)
{
	auto *found = detail::drive(disk);
	if (found == nullptr || buffer.size() / 512 < count) {
		return false;
	}
	return detail::cache.read(*found, lba, count, buffer.data());
}

bool write(const Disk disk, const std::uint64_t lba, const std::uint32_t count, const std::span<const std::byte> data)
{
	auto *found = detail::writable_drive(disk);
	if (found == nullptr || lba == 0 || data.size() / 512 < count) {
		return false;
	}
	detail::mark_unflushed(detail::number_of(disk), uptime::milliseconds());
	const bool done = detail::cache.write(*found, lba, count, data.data());
	// Also after a failed write: cached copies of these sectors may have
	// changed, so readers should read them again
	// (false: nobody is told; the write itself stands)
	static_cast<void>(events::publish(
		events::Event{detail::topic, ata::SECTORS_WRITTEN, detail::number_of(disk), 0, {lba, count}}));
	return done;
}

bool write_boot(const Disk disk, const std::span<const std::byte> data)
{
	auto *found = detail::writable_drive(disk);
	if (found == nullptr || data.size() != 512) {
		return false;
	}
	const bool done = detail::cache.write(*found, 0, 1, data.data()) && detail::cache.flush(*found);
	static_cast<void>(events::publish(
		events::Event{detail::topic, ata::SECTORS_WRITTEN, detail::number_of(disk), 0, {0, 1}}));
	read_table_again(disk);
	return done;
}

bool flush(const Disk disk)
{
	auto *found = detail::writable_drive(disk);
	if (found == nullptr) {
		return false;
	}
	std::uint32_t since = 0;
	const bool was_unflushed = detail::take_unflushed(detail::number_of(disk), 0, since);
	const bool done = detail::cache.flush(*found);
	if (!done && was_unflushed) {
		detail::mark_unflushed(detail::number_of(disk), since);
	}
	return done;
}

ata::CacheCounters cache_counters()
{
	return detail::cache.counters();
}

bool flush_all()
{
	bool all_done = true;
	for (std::uint32_t number = 0; number < DISKS; ++number) {
		const auto disk = static_cast<Disk>(number);
		if (detail::writable_drive(disk) != nullptr && !disks::flush(disk)) {
			all_done = false;
		}
	}
	return all_done;
}

bool allow_writes(const Disk disk, const std::uint32_t program)
{
	const auto *const found = detail::drive(disk);
	if (found == nullptr || !found->is_writable()) {
		return false;
	}
	if (detail::writable_drive(disk) == nullptr) {
		detail::is_allowed[detail::number_of(disk)] = true;
		qos::TextLine line;
		line.add("ata: disk ").add_number(detail::number_of(disk)).add(" may be written from now on (program ")
			.add_number(program).add(")\n");
		debug::print(line.view());
	}
	return true;
}

std::uint32_t report(const Disk disk, const ata::Report kind, const std::span<std::uint8_t, ata::REPORT_SIZE> out)
{
	auto *found = detail::drive(disk);
	if (found == nullptr) {
		return 0;
	}
	const qos::SpinLock::HoldKeepingInterrupts command{found->command_lock()};
	return found->report(kind, out);
}

bool table(const Disk disk, Table &table)
{
	qos::storage::partition_table::Table found;
	if (!detail::partitions.table(detail::number_of(disk), found)) {
		return false;
	}
	table = Table{};
	table.scheme = static_cast<ata::Scheme>(found.scheme);	// the same values (checked above)
	table.count = found.count;
	table.flags = found.flags;
	table.disk_signature = found.disk_signature;
	table.disk_sectors = disks::sectors(disk);
	memcpy(table.disk_guid, found.disk_guid, sizeof(table.disk_guid));
	return true;
}

bool partition(const Disk disk, const std::uint32_t index, Partition &partition)
{
	qos::storage::partition_table::Partition found;
	if (!detail::partitions.partition(detail::number_of(disk), index, found)) {
		return false;
	}
	partition = detail::exported(found);
	return true;
}

bool numbered_partition(const Disk disk, const std::uint32_t number, qos::storage::partition_table::Partition &partition)
{
	return detail::partitions.numbered(detail::number_of(disk), number, partition);
}

bool read_partition(const Disk disk, const std::uint32_t index, const std::uint64_t lba, const std::uint32_t count,
	const std::span<std::byte> buffer)
{
	qos::storage::partition_table::Partition found;
	return detail::partitions.partition(detail::number_of(disk), index, found) && detail::fits(found, lba, count)
		&& disks::read(disk, found.first_sector + lba, count, buffer);
}

bool write_partition(const Disk disk, const std::uint32_t index, const std::uint64_t lba, const std::uint32_t count,
	const std::span<const std::byte> data)
{
	qos::storage::partition_table::Partition found;
	return detail::partitions.partition(detail::number_of(disk), index, found) && detail::fits(found, lba, count)
		&& disks::write(disk, found.first_sector + lba, count, data);
}

bool is_booted_from_memory()
{
	return detail::is_read_only;
}

bool is_writable(const Disk disk)
{
	return detail::writable_drive(disk) != nullptr;
}

bool write_table(const Disk disk, const std::uint64_t lba, const std::uint32_t count, const std::span<const std::uint8_t> data)
{
	auto *found = detail::writable_drive(disk);
	if (found == nullptr || data.size() / 512 < count) {
		return false;
	}
	detail::mark_unflushed(detail::number_of(disk), uptime::milliseconds());
	const bool done = detail::cache.write(*found, lba, count, data.data());
	static_cast<void>(events::publish(
		events::Event{detail::topic, ata::SECTORS_WRITTEN, detail::number_of(disk), 0, {lba, count}}));
	return done;
}

void read_table_again(const Disk disk)
{
	auto *found = detail::drive(disk);
	if (found == nullptr) {
		return;
	}
	detail::partitions.read(detail::number_of(disk), *found, detail::cache);
	static_cast<void>(events::publish(events::Event{detail::topic, ata::TABLE_CHANGED, detail::number_of(disk), 0, {}}));
}

void volume_written(const Disk disk, const std::uint64_t first_sector, const std::uint64_t sectors)
{
	static_cast<void>(events::publish(
		events::Event{detail::topic, ata::VOLUME_WRITTEN, detail::number_of(disk), 0, {first_sector, sectors}}));
}

} // namespace ata::disks
