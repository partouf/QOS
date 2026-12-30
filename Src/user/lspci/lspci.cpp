// lspci: the machine's PCI devices (the module pci), one line each:
// bus:slot.function, vendor:device, what it is (from its class, subclass
// and programming interface), the class bytes and revision, and its
// legacy interrupt; bridges also the bus behind them. "lspci -v" adds a
// line per BAR: I/O ports or memory, where, how big. Exits with 0.
#include "class_names.h"

#include "qos/modules/pci.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>

#include <cstdint>
#include <string_view>

using namespace std::literals;

namespace lspci::detail {

// A size as bytes, KB, MB or GB, whichever it is a whole number of
void print_size(const std::uint64_t size)
{
	constexpr std::string_view UNITS[] = {"bytes", "KB", "MB", "GB"};
	std::uint64_t value = size;
	std::uint32_t unit = 0;
	while (unit + 1 < std::size(UNITS) && value >= 1024 && value % 1024 == 0) {
		value /= 1024;
		++unit;
	}
	qos::runtime::print("{} {}", value, UNITS[unit]);
}

void print_bars(const std::uint32_t index)
{
	pci::Bar bar;
	for (std::uint32_t number = 0; number < pci::BARS; ++number) {
		if (!pci::bar(index, number, bar)) {
			continue;
		}
		if ((bar.flags & pci::BAR_IO) != 0) {
			qos::runtime::print("    BAR{}: I/O ports 0x{:04X}, ", bar.index, bar.address);
		} else {
			qos::runtime::print("    BAR{}: memory 0x{:08X}, ", bar.index, bar.address);
		}
		print_size(bar.size);
		if ((bar.flags & pci::BAR_64) != 0) {
			qos::runtime::print(", 64-bit");
		}
		if ((bar.flags & pci::BAR_PREFETCHABLE) != 0) {
			qos::runtime::print(", prefetchable");
		}
		qos::runtime::print("\n");
	}
}

} // namespace lspci::detail

int main()
{
	namespace detail = lspci::detail;
	const bool shows_bars = std::ranges::contains(qos::runtime::arguments(), "-v"sv);
	pci::Device device;
	std::uint32_t index = 0;
	for (; pci::device(index, device); ++index) {
		qos::runtime::print("{:02X}:{:02X}.{} {:04X}:{:04X} {} ({:02X}{:02X}{:02X} rev {:02X})", device.bus, device.slot,
			device.function, device.vendor, device.device, lspci::name_of(device), device.class_code, device.subclass,
			device.interface, device.revision);
		if (device.interrupt_pin != 0) {
			qos::runtime::print(", INT{} IRQ {}", static_cast<char>('A' + device.interrupt_pin - 1), device.interrupt_line);
		}
		if ((device.header_type & pci::HEADER_LAYOUT) == 1) {
			qos::runtime::print(", bus {:02X} behind it", device.secondary_bus);
		}
		qos::runtime::print("\n");
		if (shows_bars) {
			detail::print_bars(index);
		}
	}
	if (index == 0 && pci::count() == 0) {
		qos::runtime::println("lspci: no PCI devices");
	}
	return 0;
}
