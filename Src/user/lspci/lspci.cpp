// lspci: the machine's PCI devices (the module pci), one line each:
// bus:slot.function, vendor:device, what it is (from its class, subclass
// and programming interface), the class bytes and revision, and its
// legacy interrupt; bridges also the bus behind them. "lspci -v" adds a
// line per BAR: I/O ports or memory, where, how big. Exits with 0.
#include "qos/modules/pci.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>

#include <cstdint>
#include <string_view>

using namespace std::literals;

namespace lspci::detail {

struct Kind {
	std::uint8_t class_code;
	std::uint8_t subclass;	// ANY: every subclass of the class
	std::uint8_t interface;	// ANY: every interface
	std::string_view name;
};

constexpr std::uint8_t ANY = 0xFF;

// Most specific first: the first match names the device
constexpr Kind KINDS[] = {
	{0x01, 0x00, ANY, "SCSI controller"},
	{0x01, 0x01, ANY, "IDE controller"},
	{0x01, 0x02, ANY, "floppy controller"},
	{0x01, 0x04, ANY, "RAID controller"},
	{0x01, 0x05, ANY, "ATA controller"},
	{0x01, 0x06, 0x01, "SATA controller (AHCI)"},
	{0x01, 0x06, ANY, "SATA controller"},
	{0x01, 0x07, ANY, "SAS controller"},
	{0x01, 0x08, 0x02, "NVMe controller"},
	{0x01, 0x08, ANY, "non-volatile memory controller"},
	{0x01, ANY, ANY, "mass storage controller"},
	{0x02, 0x00, ANY, "Ethernet controller"},
	{0x02, 0x80, ANY, "network controller"},
	{0x02, ANY, ANY, "network controller"},
	{0x03, 0x00, ANY, "VGA controller"},
	{0x03, ANY, ANY, "display controller"},
	{0x04, 0x01, ANY, "audio device"},
	{0x04, 0x03, ANY, "HD audio controller"},
	{0x04, ANY, ANY, "multimedia controller"},
	{0x05, ANY, ANY, "memory controller"},
	{0x06, 0x00, ANY, "host bridge"},
	{0x06, 0x01, ANY, "ISA bridge"},
	{0x06, 0x04, ANY, "PCI bridge"},
	{0x06, ANY, ANY, "bridge"},
	{0x07, 0x00, ANY, "serial controller"},
	{0x07, ANY, ANY, "communication controller"},
	{0x08, ANY, ANY, "system peripheral"},
	{0x09, ANY, ANY, "input device controller"},
	{0x0C, 0x03, 0x00, "USB controller (UHCI)"},
	{0x0C, 0x03, 0x10, "USB controller (OHCI)"},
	{0x0C, 0x03, 0x20, "USB controller (EHCI)"},
	{0x0C, 0x03, 0x30, "USB controller (xHCI)"},
	{0x0C, 0x03, ANY, "USB controller"},
	{0x0C, 0x05, ANY, "SMBus controller"},
	{0x0C, ANY, ANY, "serial bus controller"},
	{0x0D, ANY, ANY, "wireless controller"},
	{0x10, ANY, ANY, "encryption controller"},
	{0x11, ANY, ANY, "signal processing controller"},
	{0x12, ANY, ANY, "processing accelerator"},
};

std::string_view name_of(const pci::Device &device)
{
	for (const auto &kind : KINDS) {
		if (kind.class_code == device.class_code && (kind.subclass == ANY || kind.subclass == device.subclass)
			&& (kind.interface == ANY || kind.interface == device.interface)) {
			return kind.name;
		}
	}
	return "unknown device"sv;
}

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
			device.function, device.vendor, device.device, detail::name_of(device), device.class_code, device.subclass,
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
