// Starting a program on a core (see starting.h)
#include "starting.h"
#include "program_table.h"

#include "qos/abi/syscall.h"
#include "qos/kernel/files.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/tasks.h"
#include "qos/kernel/threads.h"
#include "qos/kernel/usermode.h"
#include "qos/memory.h"
#include "qos/modules/channels.h"
#include "qos/modules/fs.h"

#include <atomic>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

using namespace std::literals;

namespace qos::programs::detail {

bool connect_channels(const std::string_view name, const program::Program &program, const Redirect &redirect)
{
	if (redirect.parent != ::programs::NONE) {	// first the parent's streams, then the files named
		const auto inherit = symbols::find_export<channels::inherit>();
		if (inherit == nullptr || !inherit(program.number, redirect.parent)) {
			print_line(name, ": can't take over its starter's streams"sv);
			return false;
		}
	}
	if (redirect.in.empty() && redirect.out.empty() && redirect.err.empty() && redirect.terminal == ::programs::NO_TERMINAL) {
		return true;
	}
	const auto connect_file = symbols::find_export<channels::connect_file>();
	const auto attach_terminal = symbols::find_export<channels::attach_terminal>();
	const std::string_view paths[channels::COUNT] = {redirect.in, redirect.out, redirect.err};
	constexpr std::string_view CHANNEL_NAMES[channels::COUNT] = {"in"sv, "out"sv, "err"sv};
	for (std::uint32_t channel = 0; channel < channels::COUNT; ++channel) {
		if (paths[channel].empty()) {
			if (redirect.terminal != ::programs::NO_TERMINAL
				&& (attach_terminal == nullptr || !attach_terminal(program.number, static_cast<channels::Channel>(channel),
					static_cast<channels::Terminal>(redirect.terminal)))) {
				print_line(name, ": can't lead "sv, CHANNEL_NAMES[channel], " to its terminal"sv);
				return false;
			}
			continue;
		}
		if (connect_file == nullptr || !connect_file(program.number, static_cast<channels::Channel>(channel), paths[channel],
			redirect.append)) {
			print_line(name, ": can't lead "sv, CHANNEL_NAMES[channel], " to "sv, paths[channel]);
			return false;
		}
	}
	return true;
}

// What the AP runs: the program until it exits, then everything about its
// end but its memory (page tables have no lock: the boot processor frees
// that). The AP is free again when this returns.
QOS_CALL void run_on_this_core(void *argument)
{
	auto &entry = *static_cast<ProgramEntry *>(argument);
	entry.exit_code = program::run(entry.program);
	threads::end_all(entry.program);	// its other threads end first: its memory goes after this
	program::end(entry.program, entry.exit_code);
	{
		const screen::Line line;
		vga_print(std::string_view{entry.name, entry.name_length});
		vga_print(" exited with 0x"sv);
		vga_printhex(entry.exit_code, 8);
		vga_putchar('\n');
	}
	state_of(entry).store(ProgramState::ENDED, std::memory_order_release);
}

bool is_on_boot_processor()
{
	const auto *self = cpu::current();
	return self == nullptr || self->number == 0;	// no table yet: only the BSP runs
}

bool DiskFiles::exists(const std::string_view path) const
{
	::fs::Entry entry;
	return files::status(path, entry) && entry.type == ::fs::Type::REGULAR;
}

bool DiskFiles::size(const std::string_view path, std::uint32_t &size) const
{
	::fs::Entry entry;
	if (!files::status(path, entry) || entry.type != ::fs::Type::REGULAR || entry.size > std::numeric_limits<std::uint32_t>::max()) {
		return false;
	}
	size = static_cast<std::uint32_t>(entry.size);
	return true;
}

bool DiskFiles::read(const std::string_view path, const std::uint32_t offset, const std::span<char> into) const
{
	return files::read(path, offset, into) == into.size();
}

cpu::Cpu *least_busy_shared()
{
	cpu::Cpu *best = nullptr;
	for (std::uint32_t i = 1; i < cpu::count(); ++i) {
		auto &core = cpu::get(i);
		if (cpu::takes_tasks(core) && core.state == cpu::State::RUNNING
			&& (best == nullptr || tasks::count(core) < tasks::count(*best))) {
			best = &core;
		}
	}
	return best;
}

cpu::Cpu *claim_idle_waiting(const ::programs::Sharing sharing)
{
	if (!cpu::could_take(sharing)) {
		return nullptr;
	}
	struct Claim {
		::programs::Sharing sharing;
		cpu::Cpu *core;
	} claim{sharing, nullptr};
	forwarded_calls::serve_until([](void *argument) {
		auto &wanted = *static_cast<Claim *>(argument);
		wanted.core = cpu::claim_idle(wanted.sharing);
		return wanted.core != nullptr;
	}, &claim);
	return claim.core;
}

Started failed(const run::Result result)
{
	return Started{result, syscall::ERROR};
}

Started start_in(ProgramEntry &entry, cpu::Cpu &core, const std::string_view name, const program::Program &program,
	const std::span<const std::string_view> arguments, const ProgramEntry *original)
{
	// a finished entry being reused: nobody reads it while it is filled
	state_of(entry).store(ProgramState::FREE, std::memory_order_release);
	entry.program = program;
	entry.usage = program::Usage{};
	entry.program.usage = &entry.usage;
	entry.name_length = name.size() < MAX_NAME ? name.size() : MAX_NAME;
	memcpy(entry.name, name.data(), entry.name_length);
	entry.command_length = 0;
	entry.is_copy = original != nullptr;
	if (original != nullptr) {
		add_to_command(entry, {original->command, original->command_length});
	} else {
		add_to_command(entry, name);
		for (const auto argument : arguments) {
			add_to_command(entry, " "sv);
			add_to_command(entry, argument);
		}
	}
	entry.cpu = core.number;
	entry.exit_code = 0;
	entry.started = next_start();
	state_of(entry).store(ProgramState::RUNNING, std::memory_order_relaxed);
	{
		const screen::Line line;
		vga_print("Running "sv);
		vga_print(name);
		vga_print(" on CPU 0x"sv);
		vga_printhex(core.number, 2);
		vga_print(", entry 0x"sv);
		vga_printhex(entry.program.entry, 8);
		vga_putchar('\n');
	}
	const auto number = entry.program.number;	// before run_on: the entry belongs to the AP from then on
	if (core.shared) {
		if (!tasks::add(core, run_on_this_core, &entry)) {
			print_line(name, ": no room on its shared processor"sv);
			state_of(entry).store(ProgramState::FREE, std::memory_order_release);	// first: found RUNNING, its user can be retained (user_of)
			program::unload(entry.program);
			return failed(run::Result::NO_CORE);
		}
	} else {
		cpu::run_on(core, run_on_this_core, &entry);
	}
	return Started{run::Result::STARTED, number};
}

Started load_and_start(cpu::Cpu &core, const std::string_view name, const program::Files &files,
	const std::span<const std::string_view> arguments, const Redirect &redirect)
{
	if (!usermode::prepare(core.number)) {
		print_line(name, ": no kernel stack for its processor"sv);
		return failed(run::Result::NO_MEMORY);
	}
	auto *entry = take_entry();
	if (entry == nullptr) {
		print_line(name, ": the list of programs is full"sv);
		return failed(run::Result::LIST_FULL);
	}
	program::Program program;
	program::Failure failure;
	if (!program::load(files, name, arguments, redirect.parent, redirect.clearance, program, failure)) {
		if (files.has_refused()) {
			return failed(run::Result::NOT_A_PROGRAM);	// a file's signature: why is printed
		}
		if (failure.arguments_too_big) {
			print_line(name, ": arguments too big"sv);
			return failed(run::Result::ARGUMENTS_TOO_BIG);
		}
		if (failure.read_failed) {
			print_line(name, ": can't be read"sv);
			return failed(run::Result::READ_FAILED);
		}
		switch (failure.identity) {
		case program::Identity::QOS:
			break;	// something else is wrong with it
		case program::Identity::OTHER_SYSTEM_CALLS:
			print_line(name, ": built for another version of the system calls"sv);
			return failed(run::Result::OTHER_SYSTEM_CALLS);
		case program::Identity::LINUX:
			print_line(name, ": a Linux program"sv);
			return failed(run::Result::LINUX_PROGRAM);
		case program::Identity::OTHER_PROCESSOR:
#if defined(__x86_64__)
			print_line(name, ": a program for another processor (not x86-64)"sv);
#else
			print_line(name, ": a program for another processor (not 32-bit x86)"sv);
#endif
			return failed(run::Result::OTHER_PROCESSOR);
		case program::Identity::UNKNOWN:
			print_line(name, ": not a QOS program (no QOS note)"sv);
			return failed(run::Result::NOT_FOR_QOS);
		}
		if (!failure.missing_library().empty()) {
			print_line(name, ": no library "sv, failure.missing_library());
			return failed(run::Result::NO_LIBRARY);
		}
		if (!failure.unresolved_import().empty()) {
			print_line(name, ": unresolved import "sv, failure.unresolved_import());
			return failed(run::Result::UNRESOLVED_IMPORT);
		}
		print_line(name, ": not a valid program"sv);
		return failed(run::Result::NOT_A_PROGRAM);
	}
	program.clearance = redirect.clearance;
	if (redirect.user != nullptr) {
		program.user = users::retain(*redirect.user);
	}
	program.may_write_code = files.allows_writable_code();
	const auto *parent = running_entry(redirect.parent);
	program.family = parent != nullptr ? parent->program.family : program.number;
	if (redirect.limits != nullptr) {
		program.limits = *redirect.limits;
	}
	if (!connect_channels(name, program, redirect)) {
		program::unload(program);
		return failed(run::Result::STREAMS);
	}
	return start_in(*entry, core, name, program, arguments, nullptr);
}

} // namespace qos::programs::detail
