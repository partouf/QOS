// Running a boot file as a program, with arguments and redirected
// standard streams (see qos/kernel/programs.h): what kernel_main and the
// export programs::run (the module startup) use
#include "qos/kernel/programs.h"
#include "qos/kernel/boot_files.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/abi/syscall.h"
#include "qos/modules/channels.h"
#include "qos/vga.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::programs::run_detail {

// Connect the program's channels as redirect says (between load and run);
// false (and why printed) if one can't be connected
bool connect_channels(const std::string_view name, const program::Program &program, const Redirect &redirect)
{
	if (redirect.in.empty() && redirect.out.empty() && redirect.err.empty()) {
		return true;
	}
	const auto connect_file = reinterpret_cast<decltype(channels::connect_file) *>(symbols::function(
		symbols::lookup("_ZN8channels12connect_fileEjjSt17basic_string_viewIcSt11char_traitsIcEEb"sv)));
	const std::string_view paths[channels::COUNT] = {redirect.in, redirect.out, redirect.err};
	constexpr std::string_view CHANNEL_NAMES[channels::COUNT] = {"in"sv, "out"sv, "err"sv};
	for (std::uint32_t channel = 0; channel < channels::COUNT; ++channel) {
		if (paths[channel].empty()) {
			continue;
		}
		if (connect_file == nullptr || !connect_file(program.number, channel, paths[channel], redirect.append)) {
			vga_print(name);
			vga_print(": can't lead "sv);
			vga_print(CHANNEL_NAMES[channel]);
			vga_print(" to "sv);
			vga_println(paths[channel]);
			return false;
		}
	}
	return true;
}

} // namespace qos::programs::run_detail

namespace qos::programs {

QOS_CALL std::uint32_t run(const std::string_view name, const std::span<const std::string_view> arguments,
	const Redirect &redirect)
{
	if (program::current() != nullptr) {
		return syscall::ERROR;	// programs don't nest yet
	}
	const auto *file = boot_files::find(name);
	if (file == nullptr) {
		vga_print("No "sv);
		vga_println(name);
		return syscall::ERROR;
	}
	if (!file->executable) {
		vga_print(name);
		vga_println(": not executable"sv);
		return syscall::ERROR;
	}
	program::Program program;
	program::Failure failure;
	if (!program::load(reinterpret_cast<const void *>(file->address), file->size, name,
		arguments, program, failure)) {
		if (failure.arguments_too_big) {
			vga_print(name);
			vga_println(": arguments too big"sv);
		} else if (!failure.unresolved_import().empty()) {
			vga_print(name);
			vga_print(": unresolved import "sv);
			vga_println(failure.unresolved_import());
		} else {
			vga_print(name);
			vga_println(": not a valid program"sv);
		}
		return syscall::ERROR;
	}
	if (!run_detail::connect_channels(name, program, redirect)) {
		program::unload(program);
		return syscall::ERROR;
	}
	vga_print("Running "sv);
	vga_print(name);
	vga_print(", entry 0x"sv);
	vga_printhex(program.entry, 8);
	vga_putchar('\n');
	const auto code = program::run(program);
	program::unload(program);
	vga_print(name);
	vga_print(" exited with 0x"sv);
	vga_printhex(code, 8);
	vga_putchar('\n');
	return code;
}

} // namespace qos::programs
