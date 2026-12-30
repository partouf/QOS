#pragma once

// What hardware a module drives, stated in its file: a table of Lines in an
// ELF section of its own (SECTION), which the driver itself matches devices
// with, and which programs read from mods/ without loading the module
// (bin/hardware, the installer; Docs/HardwareSupport.md). A module without a
// table has no hardware of its own.
//
//   QOS_HARDWARE(LINES) = {
//       qos::hardware::pci_devices("Intel 82540EM", 0x8086, 0x100E, 0x100E),
//   };
//   ... qos::hardware::is_driven(LINES, device) ...	// a pci::Device

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace qos::hardware {

// Its number goes up when Line changes
constexpr std::string_view SECTION = ".qos.hardware.1";

enum class Kind : std::uint8_t {
	PCI_DEVICES = 1,	// vendor, first to last: device IDs (class_code: only of that class, or ANY)
	PCI_CLASS = 2,		// class_code, subclass, interface (or ANY)
	USB_DEVICE = 3,		// vendor, first to last: product IDs
	PROCESSOR = 4,		// vendor (a ProcessorVendor), first to last: families, first_model to last_model
	NOT_LISTED = 5,		// no bus lists it: only the driver can tell, by trying
};

constexpr std::uint8_t ANY = 0xFF;	// class_code, subclass, interface

enum class ProcessorVendor : std::uint16_t {
	OTHER = 0,
	INTEL = 1,
	AMD = 2,
};

struct Processor {
	ProcessorVendor vendor;
	std::uint16_t family;	// the extended ones added
	std::uint16_t model;
};

struct Label {
	char text[44];

	template <std::size_t N>
	consteval Label(const char (&label)[N]) : text{}	// too long: doesn't compile
	{
		static_assert(N <= sizeof(text));
		for (std::size_t i = 0; i < N; ++i) {
			text[i] = label[i];
		}
	}
};

struct Line {
	Kind kind;
	bool is_refused;	// the driver knows it and can't drive it
	std::uint8_t class_code;
	std::uint8_t subclass;
	std::uint8_t interface;
	std::uint8_t reserved[3];
	std::uint16_t vendor;
	std::uint16_t first;
	std::uint16_t last;
	std::uint16_t first_model;
	std::uint16_t last_model;
	std::uint16_t reserved_too;
	Label label;		// ends with a 0
};
static_assert(sizeof(Line) == 64);

consteval Line pci_devices(const Label label, const std::uint16_t vendor, const std::uint16_t first, const std::uint16_t last,
	const std::uint8_t class_code = ANY)
{
	return {Kind::PCI_DEVICES, false, class_code, ANY, ANY, {}, vendor, first, last, 0, 0, 0, label};
}

consteval Line pci_class(const Label label, const std::uint8_t class_code, const std::uint8_t subclass,
	const std::uint8_t interface = ANY)
{
	return {Kind::PCI_CLASS, false, class_code, subclass, interface, {}, 0, 0, 0, 0, 0, 0, label};
}

consteval Line usb_device(const Label label, const std::uint16_t vendor, const std::uint16_t product)
{
	return {Kind::USB_DEVICE, false, ANY, ANY, ANY, {}, vendor, product, product, 0, 0, 0, label};
}

consteval Line processors(const Label label, const ProcessorVendor vendor, const std::uint16_t first_family,
	const std::uint16_t last_family, const std::uint16_t first_model = 0, const std::uint16_t last_model = 0xFFFF)
{
	return {Kind::PROCESSOR, false, ANY, ANY, ANY, {}, static_cast<std::uint16_t>(vendor), first_family, last_family,
		first_model, last_model, 0, label};
}

consteval Line not_listed(const Label label)
{
	return {Kind::NOT_LISTED, false, ANY, ANY, ANY, {}, 0, 0, 0, 0, 0, 0, label};
}

consteval Line refused(Line line)
{
	line.is_refused = true;
	return line;
}

// Device: pci::Device, or what has its fields
template <typename Device>
constexpr bool is_pci_device(const Line &line, const Device &device)
{
	switch (line.kind) {
	case Kind::PCI_DEVICES:
		return device.vendor == line.vendor && device.device >= line.first && device.device <= line.last
			&& (line.class_code == ANY || device.class_code == line.class_code);
	case Kind::PCI_CLASS:
		return device.class_code == line.class_code && (line.subclass == ANY || device.subclass == line.subclass)
			&& (line.interface == ANY || device.interface == line.interface);
	default: return false;
	}
}

// Device: usb::Device, or what has its fields
template <typename Device>
constexpr bool is_usb_device(const Line &line, const Device &device)
{
	return line.kind == Kind::USB_DEVICE && device.vendor == line.vendor && device.product >= line.first
		&& device.product <= line.last;
}

constexpr bool is_processor(const Line &line, const Processor &processor)
{
	return line.kind == Kind::PROCESSOR && static_cast<std::uint16_t>(processor.vendor) == line.vendor
		&& processor.family >= line.first && processor.family <= line.last && processor.model >= line.first_model
		&& processor.model <= line.last_model;
}

// Whether the lines name the PCI device, also to refuse it
template <typename Device>
constexpr bool is_listed(const std::span<const Line> lines, const Device &device)
{
	for (const auto &line : lines) {
		if (is_pci_device(line, device)) {
			return true;
		}
	}
	return false;
}

// Whether the driver with these lines drives the PCI device
template <typename Device>
constexpr bool is_driven(const std::span<const Line> lines, const Device &device)
{
	for (const auto &line : lines) {
		if (is_pci_device(line, device)) {
			return !line.is_refused;
		}
	}
	return false;
}

} // namespace qos::hardware

// The module's table, once per module
#define QOS_HARDWARE(LINES) \
	[[gnu::used, gnu::retain, gnu::section(".qos.hardware.1")]] constexpr qos::hardware::Line LINES[]
