// Message-signalled interrupts (see msi.h; PCI Local Bus 3.0, 6.8.1)
#include "msi.h"
#include "config.h"

#include <cstdint>
#include <optional>

namespace pci::msi::detail {

constexpr std::uint32_t STATUS_HAS_CAPABILITIES = 1u << (16 + 4);	// in the word at COMMAND: the status register's bit 4
constexpr std::uint32_t CAPABILITIES = 0x34;	// the first capability's offset
constexpr std::uint8_t MSI_ID = 0x05;
constexpr std::uint32_t MOST_CAPABILITIES = 48;	// a list that loops ends here
// The message control register (the upper half of the capability's first word)
constexpr std::uint32_t CONTROL_ENABLE = 1u << 16;
constexpr std::uint32_t CONTROL_MULTIPLE = 7u << 20;	// messages enabled: 1 (0)
constexpr std::uint32_t CONTROL_64_BIT = 1u << 23;

// The MSI capability's offset in the device's configuration space
std::optional<std::uint32_t> find(const Device &device)
{
	if ((config::read(device.bus, device.slot, device.function, COMMAND) & STATUS_HAS_CAPABILITIES) == 0) {
		return std::nullopt;
	}
	auto offset = config::read(device.bus, device.slot, device.function, CAPABILITIES) & 0xFC;
	for (std::uint32_t i = 0; i < MOST_CAPABILITIES && offset != 0; ++i) {
		const auto header = config::read(device.bus, device.slot, device.function, offset);
		if ((header & 0xFF) == MSI_ID) {
			return offset;
		}
		offset = (header >> 8) & 0xFC;
	}
	return std::nullopt;
}

} // namespace pci::msi::detail

namespace pci::msi {

bool enable(const Device &device, const std::uint64_t address, const std::uint32_t data)
{
	namespace detail = pci::msi::detail;
	const auto capability = detail::find(device);
	if (!capability) {
		return false;
	}
	const auto bus = device.bus;
	const auto slot = device.slot;
	const auto function = device.function;
	const auto header = config::read(bus, slot, function, *capability);
	const bool is_64_bit = (header & detail::CONTROL_64_BIT) != 0;
	config::write(bus, slot, function, *capability, header & ~(detail::CONTROL_ENABLE | detail::CONTROL_MULTIPLE));
	config::write(bus, slot, function, *capability + 4, static_cast<std::uint32_t>(address));
	if (is_64_bit) {
		config::write(bus, slot, function, *capability + 8, static_cast<std::uint32_t>(address >> 32));
		config::write(bus, slot, function, *capability + 12, data & 0xFFFF);
	} else {
		config::write(bus, slot, function, *capability + 8, data & 0xFFFF);
	}
	const auto command = config::read(bus, slot, function, COMMAND);
	config::write(bus, slot, function, COMMAND, (command & 0xFFFF) | COMMAND_NO_INTERRUPTS);	// no INTx besides
	config::write(bus, slot, function, *capability, (header & ~detail::CONTROL_MULTIPLE) | detail::CONTROL_ENABLE);
	return true;
}

} // namespace pci::msi
