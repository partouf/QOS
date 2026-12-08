// The HPET's main counter (qos/kernel/hpet.h). Its registers (IA-PC HPET
// specification 1.0a): capabilities at 0x000 (the period in femtoseconds
// in the upper 32 bits), configuration at 0x010 (bit 0: the main counter
// runs), the main counter at 0x0F0; read and written as 32-bit words. The
// ACPI table gives their physical address at byte 44 (a generic address
// structure from byte 40).
#include "qos/kernel/hpet.h"

#include "qos/kernel/acpi.h"
#include "qos/kernel/device_memory.h"
#include "qos/modules/acpi.h"

#include <cstdint>

namespace qos::hpet::detail {

constexpr std::uint32_t CAPABILITIES_HIGH = 0x004;
constexpr std::uint32_t CONFIGURATION = 0x010;
constexpr std::uint32_t ENABLE = 1u << 0;
constexpr std::uint32_t MAIN_COUNTER = 0x0F0;
constexpr std::uint32_t REGISTERS_SIZE = 1024;
constexpr std::uint32_t ADDRESS_OFFSET = 44;	// in the ACPI table

constinit volatile std::uint32_t *registers = nullptr;
constinit std::uint32_t period = 0;

std::uint32_t read_register(const std::uint32_t offset)
{
	return registers[offset / 4];
}

void write_register(const std::uint32_t offset, const std::uint32_t value)
{
	registers[offset / 4] = value;
}

} // namespace qos::hpet::detail

namespace qos::hpet {

QOS_CALL bool start()
{
	const auto table = qos::acpi::find("HPET");
	std::uint64_t address = 0;
	if (table == ::acpi::NONE
		|| qos::acpi::read(table, detail::ADDRESS_OFFSET, &address, sizeof(address)) != sizeof(address)) {
		return false;
	}
	const auto mapped = qos::device_memory::map(address, detail::REGISTERS_SIZE);
	if (mapped == 0) {
		return false;
	}
	detail::registers = reinterpret_cast<volatile std::uint32_t *>(mapped);
	detail::period = detail::read_register(detail::CAPABILITIES_HIGH);
	if (detail::period == 0) {	// not an HPET after all
		detail::registers = nullptr;
		return false;
	}
	detail::write_register(detail::CONFIGURATION, detail::read_register(detail::CONFIGURATION) | detail::ENABLE);
	return true;
}

QOS_CALL bool is_running()
{
	return detail::registers != nullptr;
}

QOS_CALL std::uint32_t counter()
{
	return detail::registers != nullptr ? detail::read_register(detail::MAIN_COUNTER) : 0;
}

QOS_CALL std::uint32_t period_fs()
{
	return detail::period;
}

} // namespace qos::hpet
