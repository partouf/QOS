#include "cards.h"

#include "qos/abi/hardware.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/pci.h"
#include "qos/text_line.h"

#include <cstdint>

namespace radeon::cards::detail {

constexpr std::uint16_t AMD = 0x1002;
constexpr std::uint8_t DISPLAY = 0x03;
// "Palm": Radeon HD 6310, 6250, 6320, 6290, 7310, ... in the C, E and Z
// series of 2011 and 2012. Only 0x9802 was ever tried.
constexpr std::uint16_t FIRST_PALM = 0x9802;
constexpr std::uint16_t LAST_PALM = 0x980A;
QOS_HARDWARE(DRIVEN) = {
	qos::hardware::pci_devices("AMD Radeon HD 6310 (Palm)", AMD, FIRST_PALM, LAST_PALM, DISPLAY),
};

constexpr std::uint32_t MEGABYTE = 1024 * 1024;

Found found[MOST];
std::uint32_t count;

// Whether it answers and the firmware has set it up (then it knows its
// memory); card filled in
bool identify(const std::uint32_t index, const pci::Device &device, Found &card)
{
	pci::Bar registers;
	pci::Bar memory;
	if ((pci::read(device.bus, device.slot, device.function, pci::COMMAND) & pci::COMMAND_MEMORY) == 0
		|| !pci::bar(index, registers::BAR, registers) || (registers.flags & pci::BAR_IO) != 0
		|| !pci::bar(index, registers::MEMORY_BAR, memory) || (memory.flags & pci::BAR_IO) != 0 || memory.address >> 32 != 0) {
		return false;
	}
	const auto mapped = memory::map_device(static_cast<std::uint32_t>(registers.address),
		static_cast<std::uint32_t>(registers.address >> 32), static_cast<std::uint32_t>(registers.size));
	if (mapped == 0) {
		return false;
	}
	card.registers = registers::Registers{mapped};
	const auto size = card.registers.read(registers::MEMORY_SIZE);
	const auto location = card.registers.read(registers::MEMORY_LOCATION);
	if (size == 0 || size == registers::NO_DEVICE || location == registers::NO_DEVICE) {
		return false;
	}
	constexpr std::uint32_t LOCATION_SHIFT = 24;
	card.memory_bar = static_cast<std::uint32_t>(memory.address);
	card.card = Card{
		.memory_address = std::uint64_t{location & 0xFFFF} << LOCATION_SHIFT,
		.memory_bytes = size,
		.visible_bytes = memory.size < size ? static_cast<std::uint32_t>(memory.size) : size,
		.device = device.device,
		.bus = device.bus,
		.slot = device.slot,
		.function = device.function,
		.reserved = {},
	};
	return true;
}

} // namespace radeon::cards::detail

namespace radeon::cards {

void find_all()
{
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device) && detail::count < MOST; ++index) {
		if (!qos::hardware::is_driven(detail::DRIVEN, device)) {
			continue;
		}
		qos::TextLine line;
		line.add("radeon: ").add_hex(device.device).add(" at ").add_hex(device.bus).add(":").add_hex(device.slot)
			.add(".").add_number(device.function);
		auto &card = detail::found[detail::count];
		if (!detail::identify(index, device, card)) {
			debug::print(line.add(": doesn't answer, or wasn't set up by the firmware\n").view());
			continue;
		}
		++detail::count;
		debug::print(line.add(", ").add_number(card.card.memory_bytes / detail::MEGABYTE).add("MB, ")
			.add_number(card.card.visible_bytes / detail::MEGABYTE).add("MB visible\n").view());
	}
}

Found *get(const std::uint32_t index)
{
	return index < detail::count ? &detail::found[index] : nullptr;
}

} // namespace radeon::cards
