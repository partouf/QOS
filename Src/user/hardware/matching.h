#pragma once

// Which module drives which device of a machine, and which modules a
// machine doesn't need. Pure: no QOS calls (host test
// tools/tests/hardware_test.cpp).
#include "module_file.h"

#include "qos/abi/hardware.h"
#include "qos/modules/pci.h"
#include "qos/modules/usb.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace hardware {

struct Machine {
	std::vector<pci::Device> pci;
	std::optional<std::vector<usb::Device>> usb;	// nullopt: not known, the module usb isn't loaded
	qos::hardware::Processor processor{};
};

// The module whose table names a device, and the line that does
struct Match {
	const Module *module;
	const qos::hardware::Line *line;	// is_refused: known, but not driven
};
std::optional<Match> match_of(const std::vector<Module> &modules, const pci::Device &device);
std::optional<Match> match_of(const std::vector<Module> &modules, const usb::Device &device);

enum class Need : std::uint8_t {
	NO_HARDWARE,	// it has none of its own
	HERE,		// the machine has something it drives
	NOT_KNOWN,	// nothing seen, but something it drives can't be looked up
	NOT_HERE,
};
Need need_of(const Module &module, const Machine &machine);

// The modules whose hardware isn't there; not those another module that
// stays needs
std::vector<const Module *> not_needed(const std::vector<Module> &modules, const Machine &machine);

} // namespace hardware
