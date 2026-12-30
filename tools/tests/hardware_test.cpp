// The host test of bin/hardware's pure parts: a module's file read, devices
// matched with modules, which modules a machine doesn't need. The modules
// are the ones built (Output/x86_64), if they are there.
#include "matching.h"
#include "module_file.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

int checks, failed;

void check(const bool is_right, const char *const what)
{
	++checks;
	if (!is_right) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

pci::Device pci_device(const std::uint16_t vendor, const std::uint16_t device, const std::uint8_t class_code,
	const std::uint8_t subclass, const std::uint8_t interface = 0)
{
	pci::Device made{};
	made.vendor = vendor;
	made.device = device;
	made.class_code = class_code;
	made.subclass = subclass;
	made.interface = interface;
	return made;
}

std::string names(const std::vector<const hardware::Module *> &modules)
{
	std::string text;
	for (const auto *const module : modules) {
		text += module->name + " ";
	}
	return text;
}

using qos::hardware::ProcessorVendor;

std::vector<hardware::Module> made_up()
{
	namespace lines = qos::hardware;
	return {
		{.name = "fs"},
		{.name = "ata", .lines = {lines::pci_class("SATA", 1, 6, 1), lines::not_listed("IDE")}},
		{.name = "net", .lines = {lines::pci_devices("net", 0x8086, 0x100E, 0x100F)}},
		{.name = "bce", .lines = {lines::refused(lines::pci_devices("S", 0x14E4, 0x163A, 0x163A)), lines::pci_devices("B", 0x14E4, 0x163B, 0x163B)}},
		{.name = "usb", .lines = {lines::pci_class("xHCI", 0x0C, 3, 0x30)}},
		{.name = "g19", .lines = {lines::usb_device("LCD", 0x046D, 0xC229)}, .needs = {"usb"}},
		{.name = "heat", .lines = {lines::processors("15h", ProcessorVendor::AMD, 0x15, 0x15, 0, 0x5F)}},
	};
}

void check_matching()
{
	const auto modules = made_up();
	const auto card = hardware::match_of(modules, pci_device(0x8086, 0x100F, 2, 0));
	check(card && card->module->name == "net", "a card by its number, the last of a range");
	check(!hardware::match_of(modules, pci_device(0x8086, 0x1010, 2, 0)), "the number after the range: nobody's");
	const auto refused = hardware::match_of(modules, pci_device(0x14E4, 0x163A, 2, 0));
	check(refused && refused->line->is_refused, "a card its driver refuses is known");
	const auto usb = hardware::match_of(modules, pci_device(1, 2, 0x0C, 3, 0x30));
	check(usb && usb->module->name == "usb", "a controller by its class");
	check(!hardware::match_of(modules, pci_device(1, 2, 0x0C, 3, 0x10)), "another interface of that class: nobody's");
}

void check_need()
{
	auto modules = made_up();
	hardware::Machine machine{.pci = {pci_device(0x14E4, 0x163A, 2, 0)}, .usb = std::vector<usb::Device>{},
		.processor = {ProcessorVendor::AMD, 0x15, 0x60}};
	check(names(hardware::not_needed(modules, machine)) == "net bce usb g19 heat ", "nothing here: all but ata, whose IDE can't be seen, and fs");
	machine.usb.reset();
	check(names(hardware::not_needed(modules, machine)) == "net bce heat ", "USB not known: g19 stays, and usb, which it needs");
	machine.pci.push_back(pci_device(1, 2, 0x0C, 3, 0x30));
	machine.usb.emplace();
	check(names(hardware::not_needed(modules, machine)) == "net bce g19 heat ", "a controller and no G19");
	usb::Device lcd{};
	lcd.vendor = 0x046D;
	lcd.product = 0xC229;
	machine.usb->push_back(lcd);
	machine.processor.model = 0x5F;
	check(names(hardware::not_needed(modules, machine)) == "net bce ", "a G19, and the last model with a sensor");
}

void check_file(const std::string &directory)
{
	std::ifstream stream{directory + "/g19.prt", std::ios::binary};
	const std::vector<std::uint8_t> file{std::istreambuf_iterator<char>{stream}, {}};
	if (file.empty()) {
		std::printf("no %s/g19.prt: its reading isn't checked\n", directory.c_str());
		return;
	}
	const auto module = hardware::module_of("g19", file);
	check(module && module->lines.size() == 1 && module->lines[0].vendor == 0x046D, "g19's table is read from its file");
	check(module && std::string{module->lines[0].label.text} == "Logitech G19 LCD", "with its name");
	check(module && std::ranges::contains(module->needs, std::string{"usb"}), "and that it needs usb");
	bool are_all_safe = true;
	for (std::size_t size = 0; size < file.size() / 2; size += 97) {	// (the sanitizers watch)
		const auto part = std::vector<std::uint8_t>(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(size));
		are_all_safe = !hardware::module_of("g19", part) && are_all_safe;
	}
	check(are_all_safe, "a file cut off is refused");
	auto broken = file;
	for (std::size_t at = 0; at < 64; ++at) {
		broken = file;
		broken[at] ^= 0xFF;
		static_cast<void>(hardware::module_of("g19", broken));
	}
}

} // namespace

int main()
{
	check_matching();
	check_need();
	check_file("Output/x86_64");
	std::printf("hardware: %d checks, %d failed\n", checks, failed);
	return failed == 0 ? 0 : 1;
}
