// The ring 0 module ata: ATA disks for other modules (interface:
// qos/modules/ata.h), however they are attached. QKernel loads it from
// the file ata, after pci (it finds AHCI controllers through it) and
// before the modules that use it. Its init() finds the disks, unless the
// boot disk is in memory (Environment::ram_disk, memdisk): then it leaves
// the machine's disks alone and has none, so nothing QOS does can write to
// them.
//
// Disks 0-3 are the four IDE positions (IdeDrive: the legacy ports), the
// ones after them the SATA disks on AHCI ports (AhciPort), in the order
// pci lists the controllers. Every disk is a Drive (drive.h); reads and
// writes go through one cache of sectors (block_cache.h). Every write is
// published on the topic ata::TOPIC (QKernel's module events).
#include "ahci_controller.h"
#include "block_cache.h"
#include "ide_drive.h"
#include "qos/storage/ata_disk.h"
#include "qos/modules/ata.h"
#include "qos/modules/events.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>

namespace ata::detail {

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
std::uint32_t topic;	// ata::TOPIC, from init()

// The disk with that number; nullptr if there is none
qos::storage::Drive *drive(const std::uint32_t disk)
{
	return disk < ata::DISKS ? drives[disk] : nullptr;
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

std::uint32_t init(const qos::module_api::Environment &environment)
{
	topic = events::create_topic(ata::TOPIC, events::MODULES_ONLY | events::MERGE);
	if (topic == events::NONE) {
		return 1;
	}
	if (environment.ram_disk == nullptr) {
		find_disks();
	}
	return 0;	// no disks is fine too
}

} // namespace ata::detail

std::uint32_t ata::sectors(const std::uint32_t disk)
{
	const auto *found = detail::drive(disk);
	return found != nullptr ? found->sectors() : 0;
}

std::uint32_t ata::model(const std::uint32_t disk, const std::span<char> name)
{
	const auto *found = detail::drive(disk);
	if (found == nullptr) {
		return 0;
	}
	const auto text = found->model();
	for (std::uint32_t i = 0; i < text.size() && i < name.size(); ++i) {
		name[i] = text[i];
	}
	return text.size();
}

bool ata::read(const std::uint32_t disk, const std::uint32_t lba, const std::uint32_t count, const std::span<char> buffer)
{
	auto *found = detail::drive(disk);
	if (found == nullptr || buffer.size() / 512 < count) {
		return false;
	}
	return detail::cache.read(*found, lba, count, buffer.data());
}

// A cheap guard against the worst mistake: never the boot sector
bool ata::write(const std::uint32_t disk, const std::uint32_t lba, const std::uint32_t count,
	const std::span<const char> data)
{
	auto *found = detail::drive(disk);
	if (found == nullptr || lba == 0 || data.size() / 512 < count) {
		return false;
	}
	const bool done = detail::cache.write(*found, lba, count, data.data());
	// Also after a failed write: cached copies of these sectors may have
	// changed, so readers should read them again
	events::publish(events::Event{detail::topic, ata::SECTORS_WRITTEN, disk, 0, {lba, count}});
	return done;
}

bool ata::flush(const std::uint32_t disk)
{
	auto *found = detail::drive(disk);
	return found != nullptr && detail::cache.flush(*found);
}

namespace ata::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<ata::sectors>("sectors"),
	qos::module_api::export_function<ata::model>("model"),
	qos::module_api::export_function<ata::read>("read", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::write>("write", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<ata::flush>("flush", qos::module_api::MODULES_ONLY),
};

} // namespace ata::detail

QOS_MODULE("ata", ata::detail::EXPORTS, ata::detail::init);
