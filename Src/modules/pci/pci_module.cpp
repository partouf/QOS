// The ring 0 module pci: the machine's PCI devices (interface:
// qos/modules/pci.h). Its init() looks at every bus, slot and function
// once, through configuration mechanism 1 (an address written to 0xCF8,
// the word read from 0xCFC; every PC has it), and keeps what it finds; the
// list doesn't change after that, so reading it needs no lock. A slot's
// function 0 answers for all of it: no vendor there (0xFFFF) means no
// device; the others are only looked at when function 0 says
// MULTI_FUNCTION. Each pair of port accesses holds the configuration lock,
// so two processors can't mix their addresses.
//
// BARs are sized as usual: all ones written, what reads back says which
// address bits the device decodes, then the old value back. Meanwhile the
// device's I/O and memory decoding is off (the command register), so it
// doesn't answer at the all-ones address; host bridges are left alone
// (they may stop answering for the memory the CPU runs from), as Linux
// does.
#include "qos/io.h"
#include "qos/spinlock.h"
#include "qos/modules/pci.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace pci::detail {

constexpr std::uint16_t CONFIG_ADDRESS = 0xCF8;
constexpr std::uint16_t CONFIG_DATA = 0xCFC;
constexpr std::uint32_t ENABLE = 1u << 31;
constexpr std::uint32_t BUSES = 256;
constexpr std::uint32_t SLOTS = 32;
constexpr std::uint32_t FUNCTIONS = 8;
constexpr std::uint32_t CONFIG_SIZE = 256;
constexpr std::uint16_t NO_VENDOR = 0xFFFF;

// Configuration space offsets (of the 32-bit words)
constexpr std::uint32_t ID = 0x00;		// vendor (bits 0-15), device (16-31)
constexpr std::uint32_t CLASS = 0x08;		// revision, interface, subclass, class
constexpr std::uint32_t HEADER = 0x0C;		// header type in bits 16-23
constexpr std::uint32_t SUBSYSTEM = 0x2C;	// layout 0: subsystem vendor, subsystem
constexpr std::uint32_t BRIDGE_BUSES = 0x18;	// layout 1: primary, secondary (bits 8-15), subordinate
constexpr std::uint32_t INTERRUPT = 0x3C;	// line (bits 0-7), pin (8-15)
constexpr std::uint32_t FIRST_BAR = 0x10;
constexpr std::uint32_t DECODING = 0x3;		// command: I/O space, memory space

// BAR bits
constexpr std::uint32_t BAR_IS_IO = 1u << 0;
constexpr std::uint32_t BAR_TYPE = 0x6;		// memory: 0 32-bit, 4 64-bit
constexpr std::uint32_t BAR_TYPE_64 = 0x4;
constexpr std::uint32_t BAR_PREFETCH = 1u << 3;
constexpr std::uint32_t IO_ADDRESS = ~0x3u;
constexpr std::uint32_t MEMORY_ADDRESS = ~0xFu;
constexpr std::uint32_t IO_LIMIT = 0xFFFF;	// I/O addresses are 16 bits, whatever the upper ones read
constexpr std::uint8_t HOST_BRIDGE_CLASS = 0x06;
constexpr std::uint8_t HOST_BRIDGE_SUBCLASS = 0x00;

constexpr std::uint8_t LAYOUT_DEVICE = 0;
constexpr std::uint8_t LAYOUT_BRIDGE = 1;

// What init() found about one function
struct Found {
	Device device;
	Bar bars[BARS];	// size 0: none
};

qos::SpinLock config_lock;
std::vector<Found> *devices;	// made by init(): no global constructors in a module

std::uint32_t read_config(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function,
	const std::uint32_t offset)
{
	const qos::SpinLock::Hold hold{config_lock};
	qos::outl(CONFIG_ADDRESS, ENABLE | bus << 16 | slot << 11 | function << 8 | (offset & 0xFC));
	return qos::inl(CONFIG_DATA);
}

void write_config(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function,
	const std::uint32_t offset, const std::uint32_t value)
{
	const qos::SpinLock::Hold hold{config_lock};
	qos::outl(CONFIG_ADDRESS, ENABLE | bus << 16 | slot << 11 | function << 8 | (offset & 0xFC));
	qos::outl(CONFIG_DATA, value);
}

// The word at offset after all ones were written there (the old value back
// afterwards is the caller's)
std::uint32_t probe_config(const Device &device, const std::uint32_t offset)
{
	write_config(device.bus, device.slot, device.function, offset, 0xFFFFFFFF);
	return read_config(device.bus, device.slot, device.function, offset);
}

// The BARs of a device: as many as its layout has (6, a bridge 2)
void read_bars(Found &found)
{
	const auto &device = found.device;
	const auto layout = device.header_type & HEADER_LAYOUT;
	const std::uint32_t count = layout == LAYOUT_DEVICE ? BARS : layout == LAYOUT_BRIDGE ? 2 : 0;
	if (count == 0) {
		return;
	}
	const auto command = read_config(device.bus, device.slot, device.function, COMMAND);
	const bool keeps_decoding = device.class_code == HOST_BRIDGE_CLASS && device.subclass == HOST_BRIDGE_SUBCLASS;
	if (!keeps_decoding) {
		write_config(device.bus, device.slot, device.function, COMMAND, command & ~DECODING & 0xFFFF);
	}
	for (std::uint32_t index = 0; index < count; ++index) {
		const auto offset = FIRST_BAR + 4 * index;
		const auto low = read_config(device.bus, device.slot, device.function, offset);
		const auto probed_low = probe_config(device, offset);
		write_config(device.bus, device.slot, device.function, offset, low);
		auto &bar = found.bars[index];
		bar.index = static_cast<std::uint8_t>(index);
		if ((low & BAR_IS_IO) != 0) {
			const auto mask = probed_low & IO_ADDRESS & IO_LIMIT;
			bar.flags = BAR_IO;
			bar.address = low & IO_ADDRESS & IO_LIMIT;
			bar.size = mask == 0 ? 0 : (~mask & IO_LIMIT) + 1;
			continue;
		}
		std::uint64_t address = low & MEMORY_ADDRESS;
		std::uint64_t mask = probed_low & MEMORY_ADDRESS;
		if ((low & BAR_TYPE) == BAR_TYPE_64 && index + 1 < count) {
			const auto high = read_config(device.bus, device.slot, device.function, offset + 4);
			const auto probed_high = probe_config(device, offset + 4);
			write_config(device.bus, device.slot, device.function, offset + 4, high);
			address |= std::uint64_t{high} << 32;
			mask |= std::uint64_t{probed_high} << 32;
			bar.flags = BAR_64;
			++index;	// the upper half: no BAR of its own
		} else {
			mask |= 0xFFFFFFFF00000000;	// a 32-bit BAR decodes nothing above
		}
		if ((low & BAR_PREFETCH) != 0) {
			bar.flags |= BAR_PREFETCHABLE;
		}
		bar.address = address;
		bar.size = (mask & 0xFFFFFFFF) == 0 && (bar.flags & BAR_64) == 0 ? 0 : ~mask + 1;
	}
	if (!keeps_decoding) {
		write_config(device.bus, device.slot, device.function, COMMAND, command & 0xFFFF);
	}
}

std::uint8_t byte_of(const std::uint32_t word, const std::uint32_t index)
{
	return static_cast<std::uint8_t>(word >> (8 * index));
}

// What one function's configuration space says about it
Device describe(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function, const std::uint32_t id)
{
	Device found{};
	found.bus = static_cast<std::uint8_t>(bus);
	found.slot = static_cast<std::uint8_t>(slot);
	found.function = static_cast<std::uint8_t>(function);
	found.vendor = static_cast<std::uint16_t>(id);
	found.device = static_cast<std::uint16_t>(id >> 16);
	const auto class_word = read_config(bus, slot, function, CLASS);
	found.revision = byte_of(class_word, 0);
	found.interface = byte_of(class_word, 1);
	found.subclass = byte_of(class_word, 2);
	found.class_code = byte_of(class_word, 3);
	found.header_type = byte_of(read_config(bus, slot, function, HEADER), 2);
	const auto interrupt = read_config(bus, slot, function, INTERRUPT);
	found.interrupt_line = byte_of(interrupt, 0);
	found.interrupt_pin = byte_of(interrupt, 1);
	const auto layout = found.header_type & HEADER_LAYOUT;
	if (layout == LAYOUT_DEVICE) {
		const auto subsystem = read_config(bus, slot, function, SUBSYSTEM);
		found.subsystem_vendor = static_cast<std::uint16_t>(subsystem);
		found.subsystem = static_cast<std::uint16_t>(subsystem >> 16);
	} else if (layout == LAYOUT_BRIDGE) {
		found.secondary_bus = byte_of(read_config(bus, slot, function, BRIDGE_BUSES), 1);
	}
	return found;
}

void add(const Device &device)
{
	Found found{};
	found.device = device;
	read_bars(found);
	devices->push_back(found);
}

void scan()
{
	for (std::uint32_t bus = 0; bus < BUSES; ++bus) {
		for (std::uint32_t slot = 0; slot < SLOTS; ++slot) {
			const auto id = read_config(bus, slot, 0, ID);
			if (static_cast<std::uint16_t>(id) == NO_VENDOR) {
				continue;
			}
			const auto first = describe(bus, slot, 0, id);
			add(first);
			if ((first.header_type & MULTI_FUNCTION) == 0) {
				continue;
			}
			for (std::uint32_t function = 1; function < FUNCTIONS; ++function) {
				const auto function_id = read_config(bus, slot, function, ID);
				if (static_cast<std::uint16_t>(function_id) != NO_VENDOR) {
					add(describe(bus, slot, function, function_id));
				}
			}
		}
	}
}

std::uint32_t init(const qos::module_api::Environment &)
{
	devices = new std::vector<Found>;
	scan();
	return 0;	// no devices is a list too
}

} // namespace pci::detail

bool pci::device(const std::uint32_t index, const std::span<char> out)
{
	if (out.size() != sizeof(Device) || index >= detail::devices->size()) {
		return false;
	}
	memcpy(out.data(), &(*detail::devices)[index].device, sizeof(Device));
	return true;
}

bool pci::bar(const std::uint32_t device, const std::uint32_t index, const std::span<char> out)
{
	if (out.size() != sizeof(Bar) || device >= detail::devices->size() || index >= BARS) {
		return false;
	}
	const auto &found = (*detail::devices)[device].bars[index];
	if (found.size == 0) {
		return false;
	}
	memcpy(out.data(), &found, sizeof(Bar));
	return true;
}

std::uint32_t pci::count()
{
	return detail::devices->size();
}

std::uint32_t pci::read(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function,
	const std::uint32_t offset)
{
	if (bus >= detail::BUSES || slot >= detail::SLOTS || function >= detail::FUNCTIONS || offset >= detail::CONFIG_SIZE) {
		return NONE;
	}
	return detail::read_config(bus, slot, function, offset);
}

void pci::write(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function, const std::uint32_t offset,
	const std::uint32_t value)
{
	if (bus < detail::BUSES && slot < detail::SLOTS && function < detail::FUNCTIONS && offset < detail::CONFIG_SIZE) {
		detail::write_config(bus, slot, function, offset, value);
	}
}

namespace pci::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(pci::device)>("device"),
	qos::module_api::export_function<pci::count>("count"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::uint32_t, std::span<char>)>(pci::bar)>("bar"),
	qos::module_api::export_function<pci::read>("read", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<pci::write>("write", qos::module_api::MODULES_ONLY),
};

} // namespace pci::detail

QOS_MODULE("pci", pci::detail::EXPORTS, pci::detail::init);
