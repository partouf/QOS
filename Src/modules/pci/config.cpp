// PCI configuration space (config.h)
#include "config.h"

#include "qos/io.h"
#include "qos/spinlock.h"

#include <cstdint>

namespace pci::config::detail {

constexpr std::uint16_t CONFIG_ADDRESS = 0xCF8;
constexpr std::uint16_t CONFIG_DATA = 0xCFC;
constexpr std::uint32_t ENABLE = 1u << 31;

qos::SpinLock lock;

std::uint32_t address_of(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function,
	const std::uint32_t offset)
{
	return ENABLE | bus << 16 | slot << 11 | function << 8 | (offset & 0xFC);
}

} // namespace pci::config::detail

namespace pci::config {

bool is_valid(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function, const std::uint32_t offset)
{
	return bus < BUSES && slot < SLOTS && function < FUNCTIONS && offset < SIZE;
}

std::uint32_t read(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function,
	const std::uint32_t offset)
{
	const qos::SpinLock::Hold hold{detail::lock};
	qos::outl(detail::CONFIG_ADDRESS, detail::address_of(bus, slot, function, offset));
	return qos::inl(detail::CONFIG_DATA);
}

void write(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function, const std::uint32_t offset,
	const std::uint32_t value)
{
	const qos::SpinLock::Hold hold{detail::lock};
	qos::outl(detail::CONFIG_ADDRESS, detail::address_of(bus, slot, function, offset));
	qos::outl(detail::CONFIG_DATA, value);
}

} // namespace pci::config
