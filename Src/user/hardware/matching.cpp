// Modules and devices (see matching.h)
#include "matching.h"

#include <algorithm>
#include <ranges>

namespace hardware::detail {

bool needs(const Module &module, const std::string_view name)
{
	return std::ranges::contains(module.needs, name);
}

template <typename IsNamed>
std::optional<Match> first_match(const std::vector<Module> &modules, const IsNamed is_named)
{
	for (const auto &module : modules) {
		const auto line = std::ranges::find_if(module.lines, is_named);
		if (line != module.lines.end()) {
			return Match{&module, &*line};
		}
	}
	return std::nullopt;
}

Need need_of(const qos::hardware::Line &line, const Machine &machine)
{
	namespace lines = qos::hardware;
	const auto here_if = [](const bool is_here) { return is_here ? Need::HERE : Need::NOT_HERE; };
	if (line.is_refused) {
		return Need::NOT_HERE;
	}
	switch (line.kind) {
	case lines::Kind::PCI_DEVICES:
	case lines::Kind::PCI_CLASS:
		return here_if(std::ranges::any_of(machine.pci, [&](const pci::Device &device) { return lines::is_pci_device(line, device); }));
	case lines::Kind::USB_DEVICE:
		if (!machine.usb) {
			return Need::NOT_KNOWN;
		}
		return here_if(std::ranges::any_of(*machine.usb, [&](const usb::Device &device) { return lines::is_usb_device(line, device); }));
	case lines::Kind::PROCESSOR: return here_if(lines::is_processor(line, machine.processor));
	case lines::Kind::NOT_LISTED: break;
	}
	return Need::NOT_KNOWN;
}

} // namespace hardware::detail

namespace hardware {

std::optional<Match> match_of(const std::vector<Module> &modules, const pci::Device &device)
{
	return detail::first_match(modules, [&](const qos::hardware::Line &line) { return qos::hardware::is_pci_device(line, device); });
}

std::optional<Match> match_of(const std::vector<Module> &modules, const usb::Device &device)
{
	return detail::first_match(modules, [&](const qos::hardware::Line &line) { return qos::hardware::is_usb_device(line, device); });
}

Need need_of(const Module &module, const Machine &machine)
{
	if (module.lines.empty()) {
		return Need::NO_HARDWARE;
	}
	auto need = Need::NOT_HERE;
	for (const auto &line : module.lines) {
		need = std::min(need, detail::need_of(line, machine));	// HERE before NOT_KNOWN before NOT_HERE
	}
	return need;
}

std::vector<const Module *> not_needed(const std::vector<Module> &modules, const Machine &machine)
{
	std::vector<const Module *> off;
	for (const auto &module : modules) {
		if (need_of(module, machine) == Need::NOT_HERE) {
			off.push_back(&module);
		}
	}
	// keeping one can make another needed: until nothing changes
	const auto is_needed = [&](const Module *candidate) {
		return std::ranges::any_of(modules, [&](const Module &module) {
			return !std::ranges::contains(off, &module) && detail::needs(module, candidate->name);
		});
	};
	for (;;) {
		const auto needed = std::ranges::find_if(off, is_needed);
		if (needed == off.end()) {
			return off;
		}
		off.erase(needed);
	}
}

} // namespace hardware
