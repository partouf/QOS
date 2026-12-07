// The ring 0 module ata: ATA disks for other modules (interface:
// qos/modules/ata.h). QKernel loads it from the file ata, before the
// modules that use it. Its init() probes the four positions, unless the
// boot disk is in memory (Environment::ram_disk, memdisk): then it leaves
// the machine's disks alone and has none, so nothing QOS does can write to
// them. Reads and
// writes go through one cache of sectors (block_cache.h). Every write is
// published on the topic ata::TOPIC (QKernel's module events).
#include "block_cache.h"
#include "qos/storage/ata_disk.h"
#include "qos/modules/ata.h"
#include "qos/modules/events.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>

namespace ata::detail {

constexpr std::uint32_t DISKS = 4;

// Constant-initialised (qos::storage::AtaDisk's constructor is constexpr): .data
qos::storage::AtaDisk disks[DISKS] = {
	{qos::storage::AtaDisk::PRIMARY, false},
	{qos::storage::AtaDisk::PRIMARY, true},
	{qos::storage::AtaDisk::SECONDARY, false},
	{qos::storage::AtaDisk::SECONDARY, true},
};
bool present[DISKS];	// an ATA disk this driver can read
constinit qos::storage::BlockCache cache;	// zero: .bss
std::uint32_t topic;	// ata::TOPIC, from init()

std::uint32_t init(const qos::module_api::Environment &environment)
{
	topic = events::create_topic(ata::TOPIC, events::MODULES_ONLY | events::MERGE);
	if (topic == events::NONE) {
		return 1;
	}
	for (std::uint32_t i = 0; i < DISKS && environment.ram_disk == nullptr; ++i) {
		present[i] = disks[i].probe() == qos::storage::AtaDisk::Kind::ATA;
	}
	return 0;	// no disks is fine too
}

} // namespace ata::detail

std::uint32_t ata::sectors(const std::uint32_t disk)
{
	return disk < detail::DISKS && detail::present[disk] ? detail::disks[disk].block_count() : 0;
}

std::uint32_t ata::model(const std::uint32_t disk, const std::span<char> name)
{
	if (disk >= detail::DISKS || !detail::present[disk]) {
		return 0;
	}
	const auto text = detail::disks[disk].model();
	for (std::uint32_t i = 0; i < text.size() && i < name.size(); ++i) {
		name[i] = text[i];
	}
	return text.size();
}

bool ata::read(const std::uint32_t disk, const std::uint32_t lba, const std::uint32_t count, const std::span<char> buffer)
{
	if (disk >= detail::DISKS || !detail::present[disk] || buffer.size() / 512 < count) {
		return false;
	}
	return detail::cache.read(detail::disks[disk], lba, count, buffer.data());
}

// A cheap guard against the worst mistake: never the boot sector
bool ata::write(const std::uint32_t disk, const std::uint32_t lba, const std::uint32_t count,
	const std::span<const char> data)
{
	if (disk >= detail::DISKS || !detail::present[disk] || lba == 0 || data.size() / 512 < count) {
		return false;
	}
	const bool done = detail::cache.write(detail::disks[disk], lba, count, data.data());
	// Also after a failed write: cached copies of these sectors may have
	// changed, so readers should read them again
	events::publish(events::Event{detail::topic, ata::SECTORS_WRITTEN, disk, 0, {lba, count}});
	return done;
}

bool ata::flush(const std::uint32_t disk)
{
	if (disk >= detail::DISKS || !detail::present[disk]) {
		return false;
	}
	return detail::cache.flush(detail::disks[disk]);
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
