#pragma once

// A module's file in mods/, as far as its hardware goes: its table
// (qos/abi/hardware.h) and which modules it needs. Read without loading it.
// Pure: no QOS calls (host test tools/tests/hardware_test.cpp).
#include "qos/abi/hardware.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hardware {

struct Module {
	std::string name;
	bool is_installed = true;	// in mods/; else known from lib/drivers
	std::uint64_t size = 0;	// of the file, in bytes
	std::vector<qos::hardware::Line> lines{};	// none: no hardware of its own
	std::vector<std::string> needs{};		// other modules, QKernel's own included
};

// lines and needs out of the ELF file; nullopt if it isn't one, or is damaged
std::optional<Module> module_of(std::string name, std::span<const std::uint8_t> file);

// lib/drivers (tools/driver_list.py): every driver's lines, installed or not
std::vector<Module> drivers_of(std::span<const std::uint8_t> file);

} // namespace hardware
