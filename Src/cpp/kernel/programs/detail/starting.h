// Starting a program on a core (starting.cpp): choosing the core, loading
// it, connecting its streams, handing it to its AP
#pragma once

#include "program_table.h"

#include "qos/kernel/cpu.h"
#include "qos/kernel/program.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/screen.h"
#include "qos/vga.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::programs::detail {

// One line of pieces, whole: programs on other processors print meanwhile
template <typename... Pieces>
void print_line(const Pieces... pieces)
{
	const screen::Line line;
	(vga_print(std::string_view{pieces}), ...);
	vga_putchar('\n');
}

bool is_on_boot_processor();

Started failed(run::Result result);

// The disk, through the module fs: a program and its libraries, read a
// piece at a time (files::read)
class DiskFiles final : public program::Files {
public:
	bool exists(std::string_view path) const override;
	bool size(std::string_view path, std::uint32_t &size) const override;
	bool read(std::string_view path, std::uint32_t offset, std::span<char> into) const override;
};

// The shared core with the fewest tasks, nullptr if none
cpu::Cpu *least_busy_shared();

// An AP that runs and has no work, claimed, waiting until one is free; the
// programs' system calls are carried out meanwhile (they may be what the
// running programs need to end). nullptr if none could ever take it.
cpu::Cpu *claim_idle_waiting(::programs::Sharing sharing);

// Connect the program's channels as redirect says (between load and run);
// false (and why printed) if one can't be connected
bool connect_channels(std::string_view name, const program::Program &program, const Redirect &redirect);

// Start a program that is ready (in memory, its streams connected) from a
// place in the list, on core; if it has no room, it is unloaded. original:
// what it is a copy of (it has no arguments of its own), else nullptr
Started start_in(ProgramEntry &entry, cpu::Cpu &core, std::string_view name, const program::Program &program,
	std::span<const std::string_view> arguments, const ProgramEntry *original);

// Load the program into an entry and start it on core (as a task on a
// shared one, else as its work)
Started load_and_start(cpu::Cpu &core, std::string_view name, const program::Files &files,
	std::span<const std::string_view> arguments, const Redirect &redirect);

} // namespace qos::programs::detail
