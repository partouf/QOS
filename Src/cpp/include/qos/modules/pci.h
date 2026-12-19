#pragma once

// The interface of the module pci (Src/modules/pci/pci_module.cpp): the
// machine's PCI devices, found once when the module starts (every bus,
// slot and function, through the configuration ports 0xCF8/0xCFC), with
// their base address registers (BARs: where the firmware put their
// registers, and how big they are). Plain C++: it needs nothing from QOS.
// Listing is open to programs (bin/lspci); reading a device's configuration
// space is for modules (drivers).
//
//   pci::Device device;
//   for (std::uint32_t index = 0; pci::device(index, device); ++index) { ... }

#include <cstdint>
#include <span>

namespace pci {

constexpr std::uint32_t NONE = 0xFFFFFFFF;

// Device::header_type
constexpr std::uint8_t HEADER_LAYOUT = 0x7F;	// 0 a device, 1 a PCI-to-PCI bridge, 2 a CardBus bridge
constexpr std::uint8_t MULTI_FUNCTION = 0x80;	// function 0 of a device with more than one

struct Device {
	std::uint8_t bus;
	std::uint8_t slot;		// 0-31
	std::uint8_t function;		// 0-7
	std::uint8_t header_type;
	std::uint16_t vendor;
	std::uint16_t device;
	std::uint8_t class_code;	// 0x01 mass storage, 0x02 network, 0x06 bridge, 0x0C serial bus, ...
	std::uint8_t subclass;
	std::uint8_t interface;		// programming interface
	std::uint8_t revision;
	std::uint16_t subsystem_vendor;	// devices only (layout 0), else 0
	std::uint16_t subsystem;
	std::uint8_t interrupt_line;	// what the firmware wrote (legacy IRQ), 0xFF none
	std::uint8_t interrupt_pin;	// 0 none, 1-4 INTA-INTD
	std::uint8_t secondary_bus;	// PCI-to-PCI bridges: the bus behind it, else 0
	std::uint8_t reserved;
};
static_assert(sizeof(Device) == 20);

// pci::device(index, out) -> fills a Device (out exactly sizeof(Device)
// bytes) for the index-th device found (in bus, slot, function order);
// false past the last one. Call the overload below.
[[nodiscard]] bool device(std::uint32_t index, std::span<char> out);

[[nodiscard]] inline bool device(const std::uint32_t index, Device &device)
{
	return pci::device(index, std::span<char>{reinterpret_cast<char *>(&device), sizeof(device)});
}

// pci::count() -> how many devices were found
std::uint32_t count();

// Bar::flags
constexpr std::uint8_t BAR_IO = 1u << 0;		// I/O ports (else memory)
constexpr std::uint8_t BAR_64 = 1u << 1;		// a 64-bit memory BAR (it takes this BAR and the next)
constexpr std::uint8_t BAR_PREFETCHABLE = 1u << 2;	// memory without side effects on reads

struct Bar {
	std::uint64_t address;	// physical (I/O: the port); 0 if the firmware didn't place it
	std::uint64_t size;	// bytes (I/O: ports)
	std::uint8_t index;	// 0-5 (bridges 0-1)
	std::uint8_t flags;	// BAR_IO, BAR_64, BAR_PREFETCHABLE
	std::uint8_t reserved[6];
};
static_assert(sizeof(Bar) == 24);

constexpr std::uint32_t BARS = 6;

// pci::bar(device, index, out) -> fills a Bar (out exactly sizeof(Bar)
// bytes) for BAR index of the device-th device; false if it has none there
// (not implemented, or the upper half of a 64-bit one). Call the overload
// below. Map a memory BAR with memory::map_device (modules).
[[nodiscard]] bool bar(std::uint32_t device, std::uint32_t index, std::span<char> out);

[[nodiscard]] inline bool bar(const std::uint32_t device, const std::uint32_t index, Bar &bar)
{
	return pci::bar(device, index, std::span<char>{reinterpret_cast<char *>(&bar), sizeof(bar)});
}

// pci::read(bus, slot, function, offset) -> the 32-bit word at offset
// (rounded down to a multiple of 4, below 256) of that function's
// configuration space; NONE (all ones, as the hardware answers) where
// there is nothing. Modules only.
std::uint32_t read(std::uint32_t bus, std::uint32_t slot, std::uint32_t function, std::uint32_t offset);

// pci::write(bus, slot, function, offset, value): the 32-bit word at
// offset, as read (a driver turning on bus mastering in the command
// register, ...). Modules only.
void write(std::uint32_t bus, std::uint32_t slot, std::uint32_t function, std::uint32_t offset, std::uint32_t value);

// Configuration space: the command register (bits 0-15 of offset 4)
constexpr std::uint32_t COMMAND = 0x04;
constexpr std::uint32_t COMMAND_IO = 1u << 0;
constexpr std::uint32_t COMMAND_MEMORY = 1u << 1;
constexpr std::uint32_t COMMAND_BUS_MASTER = 1u << 2;	// the device may read and write memory itself (DMA)
constexpr std::uint32_t COMMAND_NO_INTERRUPTS = 1u << 10;	// no legacy (INTx) interrupts

// pci::enable_msi(device, address_low, address_high, data) -> whether the
// device-th device has message-signalled interrupts: from now on its
// interrupt is a write of data to the address (interrupts::attach gives
// both), its legacy (INTx) interrupt is off. The device's own interrupt
// mask is the driver's. Modules only. Call the overload below.
bool enable_msi(std::uint32_t device, std::uint32_t address_low, std::uint32_t address_high, std::uint32_t data);

inline bool enable_msi(const std::uint32_t device, const std::uint64_t address, const std::uint32_t data)
{
	return pci::enable_msi(device, static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(address >> 32), data);
}

} // namespace pci
