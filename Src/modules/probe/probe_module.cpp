// The module probe: raw hardware access for programs (interface
// qos/modules/probe.h): the machine's registers (machine.cpp), restarting
// it (QKernel's acpi::restart), physical memory (physical_memory.cpp), the disks'
// sectors through ata. This file holds the exports.
#include "machine.h"
#include "physical_memory.h"

#include "qos/memory.h"
#include "qos/modules/acpi.h"
#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/modules/probe.h"
#include "qos/modules/programs.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>

namespace probe::detail {

constexpr std::uint32_t SECTOR_SIZE = 512;
// Raw hardware: for daemons (sbin/probed) and the system only, checked at
// every call (Export::flags' clearance limit)
constexpr std::uint32_t DAEMONS_AND_UP = qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS);

// A 64-bit value of two words (an export's argument is at most 32 bits)
std::uint64_t joined(const std::uint32_t low, const std::uint32_t high)
{
	return std::uint64_t{high} << 32 | low;
}

} // namespace probe::detail

std::uint32_t probe::port_read(const std::uint32_t port, const std::uint32_t width)
{
	return machine::port_read(static_cast<std::uint16_t>(port), width);
}

void probe::port_write(const std::uint32_t port, const std::uint32_t width, const std::uint32_t value)
{
	machine::port_write(static_cast<std::uint16_t>(port), width, value);
}

bool probe::msr_read(const std::uint32_t index, const std::span<char> out)
{
	if (out.size() != sizeof(std::uint64_t)) {
		return false;
	}
	const auto value = machine::msr_read(index);
	memcpy(out.data(), &value, sizeof(value));	// little-endian, as the interface has it
	return true;
}

void probe::msr_write(const std::uint32_t index, const std::uint32_t low, const std::uint32_t high)
{
	machine::msr_write(index, detail::joined(low, high));
}

std::uint32_t probe::control(const std::uint32_t number)
{
	return machine::control(number);
}

bool probe::memory_read(const std::uint32_t address_low, const std::uint32_t address_high, const std::span<char> out)
{
	return physical_memory::read(detail::joined(address_low, address_high), out);
}

bool probe::memory_write(const std::uint32_t address_low, const std::uint32_t address_high, const std::span<const char> data)
{
	return physical_memory::write(detail::joined(address_low, address_high), data);
}

// Whole sectors: what is past the last whole one is left alone
bool probe::disk_read(const std::uint32_t disk, const std::uint32_t lba, const std::span<char> out)
{
	const auto count = static_cast<std::uint32_t>(out.size() / detail::SECTOR_SIZE);
	return count != 0
		&& ata::read(static_cast<ata::Disk>(disk), lba, count, std::as_writable_bytes(out.first(count * detail::SECTOR_SIZE)));
}

bool probe::disk_write(const std::uint32_t disk, const std::uint32_t lba, const std::span<const char> data)
{
	const auto count = static_cast<std::uint32_t>(data.size() / detail::SECTOR_SIZE);
	return count != 0 && ata::write(static_cast<ata::Disk>(disk), lba, count, std::as_bytes(data.first(count * detail::SECTOR_SIZE)));
}

bool probe::disk_write_boot(const std::uint32_t disk, const std::span<const char> data)
{
	return ata::write_boot(static_cast<ata::Disk>(disk), std::as_bytes(data));
}

bool probe::disk_flush(const std::uint32_t disk)
{
	return ata::flush(static_cast<ata::Disk>(disk));
}

void probe::restart()
{
	// what fs and ata still hold back (each about a second)
	static_cast<void>(fs::commit_all());
	static_cast<void>(ata::flush_all());
	acpi::restart();
}

namespace probe::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<probe::port_read>("port_read", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::port_write>("port_write", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::msr_read>("msr_read", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::msr_write>("msr_write", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::control>("control", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::memory_read>("memory_read", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::memory_write>("memory_write", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::disk_read>("disk_read", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::disk_write>("disk_write", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::disk_write_boot>("disk_write_boot", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::disk_flush>("disk_flush", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<probe::restart>("restart", detail::DAEMONS_AND_UP),
};

} // namespace probe::detail

QOS_MODULE("probe", probe::detail::EXPORTS, nullptr);
