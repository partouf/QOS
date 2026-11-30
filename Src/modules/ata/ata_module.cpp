// The ring 0 module ata: ATA disks for other modules (interface:
// qos/modules/ata.h). QKernel loads it from the file ata, before the
// modules that use it. Its init() probes the four positions.
#include "qos/ata_disk.h"
#include "qos/modules/ata.h"
#include "qos/module_api.h"

#include <cstdint>
#include <span>

namespace ata::detail {

constexpr std::uint32_t DISKS = 4;

// Constant-initialised (qos::AtaDisk's constructor is constexpr): .data
qos::AtaDisk disks[DISKS] = {
	{qos::AtaDisk::PRIMARY, false},
	{qos::AtaDisk::PRIMARY, true},
	{qos::AtaDisk::SECONDARY, false},
	{qos::AtaDisk::SECONDARY, true},
};
bool present[DISKS];	// an ATA disk this driver can read

std::uint32_t init(const qos::module_api::Environment &)
{
	for (std::uint32_t i = 0; i < DISKS; ++i) {
		present[i] = disks[i].probe() == qos::AtaDisk::Kind::ATA;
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
	return detail::disks[disk].read(lba, count, buffer.data());
}

namespace ata::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<ata::sectors>("sectors"),
	qos::module_api::export_function<ata::model>("model"),
	qos::module_api::export_function<ata::read>("read", qos::module_api::MODULES_ONLY),
};

} // namespace ata::detail

QOS_MODULE("ata", ata::detail::EXPORTS, ata::detail::init, 0);
