// The ring 0 module ata: ATA disks for other modules (interface:
// qos/modules/ata.h), however they are attached. QKernel loads it from
// the file ata, after pci (it finds AHCI controllers through it) and
// before the modules that use it. Its init() finds the disks; when the
// boot disk is in memory (Environment::ram_disk, memdisk) it only reads
// them (write, write_boot and flush refuse), so nothing QOS does can
// write to a machine it was booted on that way, and what it has can still
// be listed (a server's survey, tools/make_survey_disk.sh); allow_writes
// lifts that for one disk (an installer: sbin/installer), whose sectors
// it may then also have raw (raw_access.cpp: raw_read, raw_write, raw_flush).
//
// The disks: disks.cpp; changing partition tables: table_changes.cpp. This
// file holds the exports.
#include "claims.h"
#include "command_history.h"
#include "disks.h"
#include "raw_access.h"
#include "table_changes.h"

#include "qos/memory.h"
#include "qos/modules/ata.h"
#include "qos/modules/programs.h"
#include "qos/abi/module_api.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ata::detail {

std::uint32_t init(const qos::module_api::Environment &environment)
{
	claims::start();
	return disks::start(environment) ? 0 : 1;
}

// A struct of the exports copied out of the caller's span; false if its size is wrong
template <typename T>
bool copied(const std::span<const char> from, T &to)
{
	if (from.size() != sizeof(T)) {
		return false;
	}
	memcpy(&to, from.data(), sizeof(T));	// the caller's buffer need not be aligned
	return true;
}

// A sector number of two words (an export's argument is at most 32 bits)
std::uint64_t joined(const std::uint32_t low, const std::uint32_t high)
{
	return std::uint64_t{high} << 32 | low;
}

} // namespace ata::detail

std::uint32_t ata::sectors(const Disk disk)
{
	return std::min<std::uint64_t>(disks::sectors(disk), 0xFFFFFFFFu);	// what commands reach
}

std::uint32_t ata::block_sectors(const Disk disk)
{
	return disks::block_sectors(disk);
}

std::uint32_t ata::model(const Disk disk, const std::span<char> name)
{
	const auto text = disks::model(disk);
	memcpy(name.data(), text.data(), std::min(text.size(), name.size()));
	return text.size();
}

bool ata::read(const Disk disk, const std::uint32_t lba, const std::uint32_t count, const std::span<std::byte> buffer)
{
	return disks::read(disk, lba, count, buffer);
}

bool ata::write(const Disk disk, const std::uint32_t lba, const std::uint32_t count,
	const std::span<const std::byte> data)
{
	return disks::write(disk, lba, count, data);
}

bool ata::flush(const Disk disk)
{
	return disks::flush(disk);
}

bool ata::cache_counters(const std::span<char> out)
{
	if (out.size() != sizeof(CacheCounters)) {
		return false;
	}
	const auto counters = disks::cache_counters();
	memcpy(out.data(), &counters, sizeof(counters));
	return true;
}

bool ata::flush_all()
{
	return disks::flush_all();
}

bool ata::table(const Disk disk, const std::span<char> out)
{
	Table table;
	if (out.size() != sizeof(Table) || !disks::table(disk, table)) {
		return false;
	}
	memcpy(out.data(), &table, sizeof(table));	// the caller's buffer need not be aligned
	return true;
}

bool ata::partition(const Disk disk, const std::uint32_t index, const std::span<char> out)
{
	Partition partition;
	if (out.size() != sizeof(Partition) || !disks::partition(disk, index, partition)) {
		return false;
	}
	memcpy(out.data(), &partition, sizeof(partition));
	return true;
}

bool ata::read_partition(const Disk disk, const std::uint32_t index, const std::uint32_t lba_low,
	const std::uint32_t lba_high, const std::uint32_t count, const std::span<std::byte> buffer)
{
	return disks::read_partition(disk, index, detail::joined(lba_low, lba_high), count, buffer);
}

bool ata::write_boot(const Disk disk, const std::span<const std::byte> data)
{
	return disks::write_boot(disk, data);
}

bool ata::write_partition(const Disk disk, const std::uint32_t index, const std::uint32_t lba_low,
	const std::uint32_t lba_high, const std::uint32_t count, const std::span<const std::byte> data)
{
	return disks::write_partition(disk, index, detail::joined(lba_low, lba_high), count, data);
}

std::uint32_t ata::report(const Disk disk, const Report kind, const std::span<std::byte> out)
{
	if (out.size() < REPORT_SIZE) {
		return 0;
	}
	std::uint8_t bytes[REPORT_SIZE];
	const auto given = disks::report(disk, kind, bytes);
	memcpy(out.data(), bytes, given);
	return given;
}

bool ata::add_disk(const std::span<const char> disk)
{
	AddedDisk given;
	return detail::copied(disk, given) && given.sectors != 0 && given.block_sectors != 0 && given.read != nullptr && given.model_length <= sizeof(given.model)
		&& disks::add(given);
}

bool ata::allow_writes(const Disk disk)
{
	return disks::allow_writes(disk, programs::current());
}

std::uint32_t ata::history(const std::span<char> out)
{
	return qos::storage::command_history::copy(out);
}

ata::Change ata::create_table(const Disk disk, const Scheme scheme)
{
	return table_changes::create(disk, scheme);
}

ata::Change ata::add_partition(const Disk disk, const std::span<const char> partition)
{
	NewPartition given;
	if (!detail::copied(partition, given) || given.name_length > sizeof(given.name)) {
		return Change::BAD_REQUEST;
	}
	qos::storage::partition_editor::NewPartition editable{};
	editable.first_sector = given.first_sector;
	editable.sectors = given.sectors;
	memcpy(editable.type_guid, given.type_guid, sizeof(editable.type_guid));
	editable.mbr_type = given.mbr_type;
	editable.is_active = (given.flags & PARTITION_ACTIVE) != 0;
	editable.name = std::string_view{given.name, given.name_length};	// given outlives the call below
	return table_changes::add(disk, editable);
}

ata::Change ata::drop_partition(const Disk disk, const std::uint32_t number)
{
	return table_changes::remove(disk, number);
}

ata::Change ata::set_type(const Disk disk, const std::uint32_t number, const std::span<const char> type)
{
	PartitionType given;
	if (!detail::copied(type, given)) {
		return Change::BAD_REQUEST;
	}
	qos::storage::partition_editor::PartitionType editable{};
	memcpy(editable.guid, given.type_guid, sizeof(editable.guid));
	editable.mbr_type = given.mbr_type;
	return table_changes::set_type(disk, number, editable);
}

ata::Change ata::set_active(const Disk disk, const std::uint32_t number, const bool is_active)
{
	return table_changes::set_active(disk, number, is_active);
}

ata::Change ata::write_volume(const Disk disk, const std::uint32_t number, const std::uint32_t lba_low,
	const std::uint32_t lba_high, const std::uint32_t count, const std::span<const std::byte> data)
{
	return table_changes::write_volume(disk, number, detail::joined(lba_low, lba_high), count, data);
}

ata::Change ata::finish_volume(const Disk disk, const std::uint32_t number)
{
	return table_changes::finish_volume(disk, number);
}

bool ata::claim(const Disk disk, const std::uint32_t first_sector, const std::uint32_t sectors, const Use use)
{
	return claims::add(disk, first_sector, sectors, use);
}

bool ata::release(const Disk disk, const std::uint32_t first_sector, const std::uint32_t sectors)
{
	return claims::remove(disk, first_sector, sectors);
}

ata::RawResult ata::raw_read(const Disk disk, const std::uint32_t lba, const std::span<char> out)
{
	return raw_access::read(disk, lba, std::as_writable_bytes(out));
}

ata::RawResult ata::raw_write(const Disk disk, const std::uint32_t lba, const std::span<const char> data)
{
	return raw_access::write(disk, lba, std::as_bytes(data));
}

ata::RawResult ata::raw_flush(const Disk disk)
{
	return raw_access::flush(disk);
}

namespace ata::detail {

// The table changes, write_volume and flush_all: privileged users and up
constexpr std::uint32_t PRIVILEGED_USERS_AND_UP = qos::module_api::up_to_clearance(programs::CLEARANCE_PRIVILEGED_USERS);
// Raw sectors for an installer: clearances 0 and 1 (and only from a disk in memory)
constexpr std::uint32_t MODULES_CLEARANCE_AND_UP = qos::module_api::up_to_clearance(programs::CLEARANCE_MODULES);

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<ata::sectors>("sectors"),
	qos::module_api::export_function<ata::block_sectors>("block_sectors"),
	qos::module_api::export_function<ata::model>("model"),
	qos::module_api::export_function<ata::read>("read", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::write>("write", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::write_boot>("write_boot", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::flush>("flush", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::report>("report"),
	qos::module_api::export_function<static_cast<bool (*)(std::span<const char>)>(ata::add_disk)>("add_disk",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::history>("history", qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS)),
	qos::module_api::export_function<static_cast<bool (*)(Disk, std::span<char>)>(ata::table)>("table"),
	qos::module_api::export_function<static_cast<bool (*)(Disk, std::uint32_t, std::span<char>)>(ata::partition)>(
		"partition"),
	qos::module_api::export_function<static_cast<bool (*)(Disk, std::uint32_t, std::uint32_t, std::uint32_t,
		std::uint32_t, std::span<std::byte>)>(ata::read_partition)>("read_partition", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(Disk, std::uint32_t, std::uint32_t, std::uint32_t,
		std::uint32_t, std::span<const std::byte>)>(ata::write_partition)>("write_partition", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::allow_writes>("allow_writes", qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS)),
	qos::module_api::export_function<ata::create_table>("create_table", PRIVILEGED_USERS_AND_UP),
	qos::module_api::export_function<static_cast<ata::Change (*)(Disk, std::span<const char>)>(ata::add_partition)>(
		"add_partition", PRIVILEGED_USERS_AND_UP),
	qos::module_api::export_function<ata::drop_partition>("drop_partition", PRIVILEGED_USERS_AND_UP),
	qos::module_api::export_function<static_cast<ata::Change (*)(Disk, std::uint32_t, std::span<const char>)>(
		ata::set_type)>("set_type", PRIVILEGED_USERS_AND_UP),
	qos::module_api::export_function<ata::set_active>("set_active", PRIVILEGED_USERS_AND_UP),
	qos::module_api::export_function<static_cast<ata::Change (*)(Disk, std::uint32_t, std::uint32_t, std::uint32_t,
		std::uint32_t, std::span<const std::byte>)>(ata::write_volume)>("write_volume", PRIVILEGED_USERS_AND_UP),
	qos::module_api::export_function<ata::finish_volume>("finish_volume", PRIVILEGED_USERS_AND_UP),
	qos::module_api::export_function<ata::claim>("claim", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::release>("release", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::raw_read>("raw_read", MODULES_CLEARANCE_AND_UP),
	qos::module_api::export_function<ata::raw_write>("raw_write", MODULES_CLEARANCE_AND_UP),
	qos::module_api::export_function<ata::raw_flush>("raw_flush", MODULES_CLEARANCE_AND_UP),
	qos::module_api::export_function<ata::flush_all>("flush_all", PRIVILEGED_USERS_AND_UP),
	qos::module_api::export_function<static_cast<bool (*)(std::span<char>)>(ata::cache_counters)>("cache_counters"),
};

} // namespace ata::detail

QOS_MODULE("ata", ata::detail::EXPORTS, ata::detail::init);
