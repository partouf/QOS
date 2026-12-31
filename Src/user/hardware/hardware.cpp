// hardware: this machine's PCI and USB devices and its processor, each with
// the module that drives it, the package to install for it, or that none
// does; then the modules whose device isn't here. What a module drives is
// read from its file in mods/, or from lib/drivers if it isn't installed
// (Docs/HardwareSupport.md).
// "hardware -a" also shows bridges and the like, which need no driver;
// "hardware -m" lists the modules instead, with all each one drives. Exits
// with 0, 1 if a device has no driver, 2 for wrong arguments.
#include "matching.h"
#include "this_machine.h"

#include "../lspci/class_names.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/records.h"
#include "qos/runtime/stream.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace hardware::detail {

constexpr std::uint8_t MEMORY = 0x05, BRIDGE = 0x06, SYSTEM = 0x08;	// PCI classes
constexpr std::uint8_t SERIAL_BUS = 0x0C, USB_CONTROLLER = 0x03;
constexpr std::uint8_t DISPLAY = 0x03, VGA = 0x00;

bool needs_no_driver(const pci::Device &device)
{
	return device.class_code == MEMORY || device.class_code == BRIDGE || device.class_code == SYSTEM;
}

// What it means that nothing drives the device
std::string_view without_driver(const pci::Device &device)
{
	if (device.class_code == SERIAL_BUS && device.subclass == USB_CONTROLLER) {
		return ": what is plugged in there isn't seen";
	}
	return device.class_code == DISPLAY && device.subclass == VGA ? ": text only" : "";
}

std::string missing_text(const Module &module)
{
	return is_network_driver(module.name) ? "not enabled: " + module.name : "not installed: driver-" + module.name;
}

std::string state_of(const Module &module)
{
	if (!module.is_installed) {
		return missing_text(module);
	}
	return qos::runtime::has_module(module.name) ? module.name : module.name + " (not loaded)";
}

std::string driver_text(const std::optional<Match> &match)
{
	if (!match) {
		return "no driver";
	}
	return match->line->is_refused ? "no driver (" + match->module->name + " knows it, but can't drive it)" : state_of(*match->module);
}

bool is_driven(const std::optional<Match> &match)
{
	return match && !match->line->is_refused;
}

std::string usb_text(const usb::Device &device, const std::optional<Match> &match)
{
	if ((device.flags & usb::HUB) != 0) {
		return "usb (a hub)";
	}
	if ((device.flags & usb::DISK) != 0) {
		return "usb (a disk)";
	}
	// a G19 is both a keyboard and an LCD
	return (device.flags & usb::KEYBOARD) != 0 && !match ? "usb (a keyboard)" : driver_text(match);
}

std::string names_of(const std::vector<const Module *> &modules)
{
	std::string names;
	for (const auto *const module : modules) {
		names += (names.empty() ? "" : " ") + module->name;
	}
	return names;
}

// Whether every device has a driver
bool print_devices(const Machine &machine, const std::vector<Module> &modules, const bool shows_all)
{
	bool are_all_driven = true;
	std::uint32_t left_out = 0;
	qos::runtime::println("PCI");
	for (const auto &device : machine.pci) {
		const auto match = match_of(modules, device);
		if (!match && needs_no_driver(device) && !shows_all) {
			++left_out;
			continue;
		}
		const auto driver = !match && needs_no_driver(device) ? "needs none"s
			: driver_text(match) + std::string{match ? ""sv : without_driver(device)};
		qos::runtime::println("  {:02X}:{:02X}.{}  {:04X}:{:04X}  {:<32} {}", device.bus, device.slot, device.function, device.vendor,
			device.device, match ? std::string_view{match->line->label.text} : lspci::name_of(device), driver);
		are_all_driven = are_all_driven && (is_driven(match) || needs_no_driver(device));
	}
	if (left_out != 0) {
		qos::runtime::println("  {} bridges and the like, which need no driver (-a shows them)", left_out);
	}
	qos::runtime::println("USB");
	if (!machine.usb) {
		qos::runtime::println("  not known: the module usb isn't loaded");
	} else if (machine.usb->empty()) {
		qos::runtime::println("  nothing seen");
	} else {
		for (const auto &device : *machine.usb) {
			const auto match = match_of(modules, device);
			qos::runtime::println("           {:04X}:{:04X}  {:<32} {}", device.vendor, device.product,
				match ? std::string_view{match->line->label.text} : "USB device"sv, usb_text(device, match));
			are_all_driven = are_all_driven && (device.flags != 0 || is_driven(match));
		}
	}
	const auto &processor = machine.processor;
	const auto vendor = processor.vendor == qos::hardware::ProcessorVendor::INTEL ? "Intel"sv
		: processor.vendor == qos::hardware::ProcessorVendor::AMD ? "AMD"sv : "another"sv;
	qos::runtime::println("Processor: {}, family {:X}h, model {:X}h", vendor, processor.family, processor.model);
	for (const auto &module : modules) {
		for (const auto &line : module.lines) {
			if (qos::hardware::is_processor(line, processor)) {
				qos::runtime::println("                      {:<32} {}", line.label.text, state_of(module));
			}
		}
	}
	return are_all_driven;
}

void print_advice(const Machine &machine, const std::vector<Module> &modules)
{
	std::string packages, network;
	std::vector<Module> installed;
	for (const auto &module : modules) {
		if (module.is_installed) {
			installed.push_back(module);
		} else if (need_of(module, machine) == Need::HERE) {
			(is_network_driver(module.name) ? network += " " + module.name : packages += " driver-" + module.name);
		}
	}
	if (const auto unneeded = not_needed(installed, machine); !unneeded.empty()) {
		qos::runtime::println("\nInstalled, but their device isn't here: {}", names_of(unneeded));
	}
	if (!network.empty()) {
		qos::runtime::println("\nThe network card's driver is on the disk, but not enabled:\n  sudo netmod enable{}   (then sudo reboot)", network);
	}
	if (!packages.empty()) {
		qos::runtime::println("\nQOS has drivers for devices here that aren't installed:\n  sudo pkg install{}   (then sudo reboot)", packages);
	}
}

std::string_view text_of(const Need need)
{
	switch (need) {
	case Need::NO_HARDWARE: return "no hardware of its own";
	case Need::HERE: return "here";
	case Need::NOT_KNOWN: return "can't be looked up";
	case Need::NOT_HERE: return "not here";
	}
	return "";
}

std::string numbers_of(const qos::hardware::Line &line)
{
	using qos::hardware::Kind;
	const auto range = [&] { return line.first == line.last ? fmt::format("{:04X}", line.first) : fmt::format("{:04X}-{:04X}", line.first, line.last); };
	switch (line.kind) {
	case Kind::PCI_DEVICES: return fmt::format("PCI {:04X}:{}", line.vendor, range());
	case Kind::USB_DEVICE: return fmt::format("USB {:04X}:{}", line.vendor, range());
	case Kind::PCI_CLASS: return fmt::format("PCI class {:02X}{:02X}", line.class_code, line.subclass)
		+ (line.interface != qos::hardware::ANY ? fmt::format("{:02X}", line.interface) : "");
	case Kind::PROCESSOR:
	case Kind::NOT_LISTED: break;
	}
	return {};
}

void print_modules(const Machine &machine, const std::vector<Module> &modules)
{
	for (const auto &module : modules) {
		qos::runtime::println("{:<12} {:>7} bytes  {}{}", module.name, module.size, text_of(need_of(module, machine)),
			module.is_installed ? "" : ", " + missing_text(module));
		for (const auto &line : module.lines) {
			qos::runtime::println("    {:<36} {}{}", line.label.text, numbers_of(line), line.is_refused ? " (can't drive it)" : "");
		}
	}
}

} // namespace hardware::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	const bool shows_all = arguments.size() == 1 && arguments[0] == "-a"sv;
	const bool shows_modules = arguments.size() == 1 && arguments[0] == "-m"sv;
	if (!arguments.empty() && !shows_all && !shows_modules) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: hardware [-a | -m]");
		return 2;
	}
	const auto machine = hardware::this_machine();
	const auto modules = hardware::all_modules();
	if (shows_modules) {
		hardware::detail::print_modules(machine, modules);
		return 0;
	}
	const bool are_all_driven = hardware::detail::print_devices(machine, modules, shows_all);
	hardware::detail::print_advice(machine, modules);
	return are_all_driven ? 0 : 1;
}
