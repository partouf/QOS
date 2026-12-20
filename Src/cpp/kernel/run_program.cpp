// Running a program from the disk (through the module fs), with arguments and redirected
// standard streams (see qos/kernel/programs.h): what kernel_main and the
// export programs::run (the module startup) use
#include "qos/kernel/tasks.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/files.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/growing_table.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/program.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/threads.h"
#include "qos/kernel/usermode.h"
#include "qos/abi/syscall.h"
#include "qos/modules/channels.h"
#include "qos/memory.h"
#include "qos/vga.h"

#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::programs::run_detail {

// One line of pieces, whole: programs on other processors print meanwhile
template <typename... Pieces>
void print_line(const Pieces... pieces)
{
	const screen::Line line;
	(vga_print(std::string_view{pieces}), ...);
	vga_putchar('\n');
}

// Connect the program's channels as redirect says (between load and run);
// false (and why printed) if one can't be connected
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

// The programs started with run(), by entry (not by processor): running,
// ended (the AP is free again, the boot processor hasn't freed the
// memory yet) or finished (only the number, name and exit code are left;
// the entry is reused for a new program when there is no free one, oldest
// first, and a new entry made only when every one runs or waits to be
// freed: qos/kernel/growing_table.h, added to only on the boot processor)
constexpr std::uint32_t MAX_NAME = 48;

enum class ProgramState : std::uint8_t {
	FREE,
	RUNNING,	// on its AP
	ENDED,		// it exited there; its address space waits for free_ended_programs()
	FINISHED,	// memory freed; exit_code is kept
};

struct ProgramEntry {
	program::Program program;
	char name[MAX_NAME];	// its path, copied: the caller's text may be gone when it ends
	std::uint32_t name_length;
	char command[::programs::COMMAND_LENGTH];	// programs::Origin's
	std::uint32_t command_length;
	bool is_copy;
	std::uint32_t cpu;	// where it runs or ran
	std::uint32_t exit_code;
	std::uint32_t started;	// order of start (oldest finished entry is reused first)
	ProgramState state;	// only read and written atomically
	program::Usage usage;	// its CPU time
};

constinit GrowingTable<ProgramEntry> entries;
std::uint32_t starts;

std::atomic_ref<ProgramState> state_of(ProgramEntry &entry)
{
	return std::atomic_ref<ProgramState>{entry.state};
}

// What the AP runs: the program until it exits, then everything about its
// end but its memory (frames and page tables have no lock yet: the boot
// processor frees that). The AP is free again when this returns.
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

// On the boot processor: free the memory of the programs that ended
void free_ended_programs()
{
	for (auto &entry : entries) {
		if (state_of(entry).load(std::memory_order_acquire) == ProgramState::ENDED) {
			program::free_memory(entry.program);
			state_of(entry).store(ProgramState::FINISHED, std::memory_order_relaxed);
		}
	}
}

// An entry for a new program: a free one, else the oldest finished one,
// else a new one; nullptr if the heap is full. On the boot processor.
ProgramEntry *take_entry()
{
	ProgramEntry *oldest = nullptr;
	for (auto &entry : entries) {
		const auto state = state_of(entry).load(std::memory_order_acquire);
		if (state == ProgramState::FREE) {
			return &entry;
		}
		if (state == ProgramState::FINISHED && (oldest == nullptr || entry.started < oldest->started)) {
			oldest = &entry;
		}
	}
	if (oldest != nullptr) {
		return oldest;
	}
	auto *made = entries.make();
	if (made == nullptr) {
		return nullptr;
	}
	entries.append(*made);	// FREE: readers on other cores skip it
	return &made->item;
}

bool is_on_boot_processor()
{
	const auto *self = cpu::current();
	return self == nullptr || self->number == 0;	// no table yet: only the BSP runs
}

// The disk, through the module fs: a program and its libraries, read a
// piece at a time (files::read)
class DiskFiles final : public program::Files {
public:
	bool size(const std::string_view path, std::uint32_t &size) const override
	{
		::fs::Entry entry;
		if (!files::status(path, entry) || entry.type != ::fs::Type::REGULAR) {
			return false;
		}
		size = entry.size;
		return true;
	}

	bool read(const std::string_view path, const std::uint32_t offset, const std::span<char> into) const override
	{
		return files::read(path, offset, into) == into.size();
	}
};

// The shared core with the fewest tasks, nullptr if none
cpu::Cpu *least_busy_shared()
{
	cpu::Cpu *best = nullptr;
	for (std::uint32_t i = 1; i < cpu::count(); ++i) {
		auto &core = cpu::get(i);
		if (core.shared && core.state == cpu::State::RUNNING
			&& (best == nullptr || tasks::count(core) < tasks::count(*best))) {
			best = &core;
		}
	}
	return best;
}

// An AP that runs and has no work, claimed, waiting until one is free; the
// programs' system calls are carried out meanwhile (they may be what the
// running programs need to end). nullptr if none could ever take it.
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

// The running program with that number, nullptr if there is none
ProgramEntry *running_entry(const std::uint32_t number)
{
	for (auto &entry : entries) {
		if (state_of(entry).load(std::memory_order_acquire) == ProgramState::RUNNING && entry.program.number == number) {
			return &entry;
		}
	}
	return nullptr;
}

// text at the end of entry's command, as far as it fits: printable, for
// whoever shows it on a terminal
void add_to_command(ProgramEntry &entry, const std::string_view text)
{
	for (const char c : text) {
		if (entry.command_length == sizeof(entry.command)) {
			return;
		}
		entry.command[entry.command_length++] = c >= ' ' && c <= '~' ? c : '?';
	}
}

// Start a program that is ready (in memory, its streams connected) from a
// place in the list, on core; if it has no room, it is unloaded. original:
// what it is a copy of (it has no arguments of its own), else nullptr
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
	entry.started = ++starts;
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
			program::unload(entry.program);
			state_of(entry).store(ProgramState::FREE, std::memory_order_release);
			return failed(run::Result::NO_CORE);
		}
	} else {
		cpu::run_on(core, run_on_this_core, &entry);
	}
	return Started{run::Result::STARTED, number};
}


// Load the program into an entry and start it on core (as a task on a
// shared one, else as its work)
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
	if (!program::load(files, name, arguments, redirect.parent, redirect.group, program, failure)) {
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
	program.group = redirect.group;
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

} // namespace qos::programs::run_detail

namespace qos::programs {

QOS_CALL Started start(const ::programs::IfNoFreeCore if_no_free_core, const std::string_view name,
	const std::span<const std::string_view> arguments, const Redirect &redirect)
{
	if (!run_detail::is_on_boot_processor()) {
		return run_detail::failed(run::Result::INVALID);
	}
	::fs::Entry file;
	if (!files::status(name, file) || file.type != ::fs::Type::REGULAR) {
		run_detail::print_line("No "sv, name);
		return run_detail::failed(run::Result::NO_FILE);
	}
	if ((file.flags & ::fs::EXECUTABLE) == 0) {
		run_detail::print_line(name, ": not executable"sv);
		return run_detail::failed(run::Result::NOT_EXECUTABLE);
	}
	tasks::free_ended();
	// a program that allows sharing goes to a shared core first, as a task
	auto *core = redirect.sharing != ::programs::Sharing::OWN_CORE ? run_detail::least_busy_shared() : nullptr;
	if (core == nullptr && redirect.sharing != ::programs::Sharing::ONLY) {
		core = if_no_free_core == ::programs::IfNoFreeCore::WAIT ? run_detail::claim_idle_waiting(redirect.sharing)
			: cpu::claim_idle(redirect.sharing);
	}
	run_detail::free_ended_programs();	// after the claim: also the one that just left core
	if (core == nullptr) {
		run_detail::print_line(name, cpu::ap_count() == 0
			? ": no processor runs programs (only the boot processor)"sv
			: redirect.sharing == ::programs::Sharing::ONLY && cpu::could_take(redirect.sharing)
			? ": its shared processors are full"sv
			: redirect.sharing == ::programs::Sharing::ONLY
			? ": no shared processor (it runs only on one)"sv
			: !cpu::could_take(redirect.sharing)
			? ": no unshared processor"sv
			: ": no free processor to run on"sv);
		return run_detail::failed(run::Result::NO_CORE);
	}
	const run_detail::DiskFiles files;	// read straight into the program's pages
	const auto started = run_detail::load_and_start(*core, name, files, arguments, redirect);
	if (started.result != run::Result::STARTED && !core->shared) {
		cpu::release(*core);
	}
	return started;
}

QOS_CALL Started start_copy(const program::Program &original, const std::uintptr_t entry_point, const std::uintptr_t stack,
	const usermode::ThreadData thread_data, const ::programs::Sharing sharing)
{
	using namespace run_detail;
	const auto *original_entry = running_entry(original.number);
	if (original_entry == nullptr) {
		return failed(run::Result::INVALID);
	}
	std::uint32_t family = 0;
	for (auto &entry : entries) {
		family += state_of(entry).load(std::memory_order_acquire) == ProgramState::RUNNING
			&& entry.program.family == original.family ? 1 : 0;
	}
	if (family >= original.limits.programs.current) {
		return failed(run::Result::OVER_LIMIT);
	}
	tasks::free_ended();
	free_ended_programs();
	auto *entry = take_entry();
	if (entry == nullptr) {
		return failed(run::Result::LIST_FULL);
	}
	auto *core = sharing != ::programs::Sharing::OWN_CORE ? least_busy_shared() : nullptr;
	if (core == nullptr && sharing != ::programs::Sharing::ONLY) {
		core = cpu::claim_idle(sharing);
	}
	if (core == nullptr) {
		return failed(run::Result::NO_CORE);
	}
	const std::string_view name{original_entry->name, original_entry->name_length};
	const auto give_up = [core](const run::Result why) {
		if (!core->shared) {
			cpu::release(*core);
		}
		return failed(why);
	};
	if (!usermode::prepare(core->number)) {
		return give_up(run::Result::NO_MEMORY);
	}
	program::Program copy;
	switch (program::copy(original, entry_point, stack, copy)) {
	case program::NotCopied::COPIED: break;
	case program::NotCopied::HAS_THREADS: return give_up(run::Result::INVALID);
	case program::NotCopied::NO_MEMORY: return give_up(run::Result::NO_MEMORY);
	}
	copy.thread_data = thread_data;
	const auto inherit_mounts = symbols::find_export<::fs::inherit>();
	if (!connect_channels(name, copy, {.parent = original.number}) || inherit_mounts == nullptr
		|| !inherit_mounts(copy.number, original.number)) {
		program::unload(copy);
		return give_up(run::Result::STREAMS);
	}
	const auto started = start_in(*entry, *core, name, copy, {}, original_entry);
	return started.result == run::Result::STARTED ? started : give_up(started.result);
}

QOS_CALL std::uint32_t run(const ::programs::IfNoFreeCore if_no_free_core, const std::string_view name,
	const std::span<const std::string_view> arguments, const Redirect &redirect)
{
	return start(if_no_free_core, name, arguments, redirect).number;
}

QOS_CALL std::uint32_t group_of(const std::uint32_t number)
{
	for (auto &entry : run_detail::entries) {
		if (run_detail::state_of(entry).load(std::memory_order_acquire) == run_detail::ProgramState::RUNNING
			&& entry.program.number == number) {
			return entry.program.group;
		}
	}
	return ::programs::GROUP_LOWEST;
}

namespace run_detail {

// The running entry of the program with this number, nullptr if none
ProgramEntry *running(const std::uint32_t number)
{
	for (auto &entry : entries) {
		if (state_of(entry).load(std::memory_order_acquire) == ProgramState::RUNNING && entry.program.number == number) {
			return &entry;
		}
	}
	return nullptr;
}

// Whether ancestor started number, or one of the programs it was started
// from (as far as they still run: the chain ends at one that doesn't; it
// ends anyway, a parent's number is always below its child's)
bool is_started_from(const std::uint32_t number, const std::uint32_t ancestor)
{
	auto *entry = running(number);
	while (entry != nullptr) {
		const auto parent = entry->program.parent;
		if (parent == ancestor) {
			return true;
		}
		entry = parent == ::programs::NONE || parent >= entry->program.number ? nullptr : running(parent);
	}
	return false;
}

} // namespace run_detail

QOS_CALL run::EndResult end(const std::uint32_t caller, const std::uint32_t number)
{
	if (run_detail::running(number) == nullptr) {
		return run::EndResult::NO_PROGRAM;
	}
	if (caller == ::programs::NONE || !run_detail::is_started_from(number, caller)) {
		return run::EndResult::NOT_ALLOWED;
	}
	for (auto &entry : run_detail::entries) {
		if (run_detail::state_of(entry).load(std::memory_order_acquire) == run_detail::ProgramState::RUNNING
			&& (entry.program.number == number || run_detail::is_started_from(entry.program.number, number))) {
			threads::ask_to_end(entry.program);	// its threads, and its main thread if it waits in join or wait_while
			// in ring 3 its main thread ends at once; in a call, on its way out of it
			apic::send_ipi(cpu::get(entry.cpu).apic_id, apic::END_VECTOR);
		}
	}
	return run::EndResult::ENDING;
}

QOS_CALL std::uint32_t parent_of(const std::uint32_t number)
{
	for (auto &entry : run_detail::entries) {
		if (run_detail::state_of(entry).load(std::memory_order_acquire) == run_detail::ProgramState::RUNNING
			&& entry.program.number == number) {
			return entry.program.parent;
		}
	}
	return ::programs::NONE;
}

QOS_CALL std::uint32_t family_of(const std::uint32_t number)
{
	const auto *entry = run_detail::running_entry(number);
	return entry != nullptr ? entry->program.family : ::programs::NONE;
}

QOS_CALL run::Status status(const std::uint32_t number, std::uint32_t &exit_code)
{
	for (auto &entry : run_detail::entries) {
		const auto state = run_detail::state_of(entry).load(std::memory_order_acquire);
		if (state == run_detail::ProgramState::FREE || entry.program.number != number) {
			continue;
		}
		if (state == run_detail::ProgramState::RUNNING) {
			return run::Status::RUNNING;
		}
		exit_code = entry.exit_code;
		return run::Status::ENDED;
	}
	return run::Status::NO_PROGRAM;
}

QOS_CALL bool origin_of(const std::uint32_t number, ::programs::Origin &origin)
{
	for (auto &entry : run_detail::entries) {
		if (run_detail::state_of(entry).load(std::memory_order_acquire) == run_detail::ProgramState::FREE
			|| entry.program.number != number) {
			continue;
		}
		origin = ::programs::Origin{};
		origin.parent = entry.program.parent;
		origin.is_copy = entry.is_copy ? 1 : 0;
		const auto length = entry.command_length;	// its program may change it meanwhile: never past the end
		origin.command_length = length < sizeof(origin.command) ? length : sizeof(origin.command);
		memcpy(origin.command, entry.command, origin.command_length);
		return true;
	}
	return false;
}

QOS_CALL void set_command(const std::string_view command)
{
	const auto *program = program::current();
	auto *entry = program != nullptr ? run_detail::running_entry(program->number) : nullptr;
	if (entry != nullptr) {
		entry->command_length = 0;
		run_detail::add_to_command(*entry, command);
		entry->is_copy = false;
	}
}

QOS_CALL std::uint32_t places()
{
	return run_detail::entries.size();
}

QOS_CALL bool describe(const std::uint32_t index, ::programs::Info &info)
{
	auto *found = run_detail::entries.at(index);
	if (found == nullptr) {
		return false;
	}
	auto &entry = *found;
	const auto state = run_detail::state_of(entry).load(std::memory_order_acquire);
	if (state == run_detail::ProgramState::FREE) {
		return false;
	}
	info = ::programs::Info{};
	info.number = entry.program.number;
	info.state = state == run_detail::ProgramState::RUNNING ? ::programs::INFO_RUNNING : ::programs::INFO_ENDED;
	info.cpu = entry.cpu;
	info.exit_code = entry.exit_code;
	info.cycles = program::cycles_of(entry.program);
	info.heap_bytes = entry.program.heap_end - entry.program.heap_start;
	if (state == run_detail::ProgramState::RUNNING) {	// an ended one's space may be freed any moment
		auto all = paging::count_user_pages(entry.program.space, 0, paging::KERNEL_AREA_START);
#if defined(__x86_64__)
		const auto high = paging::count_user_pages(entry.program.space, paging::HIGH_USER_START, paging::HIGH_USER_END);
		all.own += high.own;
		all.shared += high.shared;
#endif
		const auto stack = paging::count_user_pages(entry.program.space, program::LIBRARY_END, program::STACK_TOP);
		info.memory_bytes = all.own * paging::PAGE_SIZE;
		info.shared_bytes = all.shared * paging::PAGE_SIZE;
		info.stack_bytes = stack.own * paging::PAGE_SIZE;
	}
	info.name_length = entry.name_length < ::programs::INFO_NAME ? entry.name_length : ::programs::INFO_NAME;
	memcpy(info.name, entry.name, info.name_length);
	return true;
}

} // namespace qos::programs
