#pragma once

// QKernel's module programs, kernel side (Src/cpp/kernel/programs_module.cpp,
// interface qos/modules/programs.h)

#include "qos/qos.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::programs {

// Where a program's standard streams lead (module channels): a file path
// per channel, empty for the default (OUT and ERR: the screen, IN: nothing).
// append: OUT and ERR write at the file's end (false: from its start,
// over what is there; the size doesn't shrink).
struct Redirect {
	std::string_view in = {};
	std::string_view out = {};
	std::string_view err = {};
	bool append = true;
};

// Load the program name (a boot file) and run it in ring 3, with these
// arguments (copied onto its stack; the program also gets name) and its
// standard streams led where redirect says. Prints "Running ..." and
// "... exited with ...", or why it couldn't run. The exit code, or
// syscall::ERROR if it didn't run. Not while a program runs (programs
// don't nest yet): ERROR then.
QOS_CALL std::uint32_t run(std::string_view name, std::span<const std::string_view> arguments = {},
	const Redirect &redirect = {});

// Create the topic programs::TOPIC and register the exports as the module
// "programs"; after events, before any module is loaded
QOS_CALL bool register_exports();

// Publish programs::ENDED for the program with this number (program::unload)
QOS_CALL void announce_end(std::uint32_t number);

} // namespace qos::programs
