// Running a program from the disk (through the module fs), with arguments and redirected
// standard streams (see qos/kernel/programs.h); the table of programs and
// starting one are in detail/
#include "qos/kernel/programs.h"

#include "detail/program_table.h"
#include "detail/signed_files.h"
#include "detail/starting.h"

#include "qos/kernel/apic.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/files.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/signatures.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/tasks.h"
#include "qos/kernel/threads.h"
#include "qos/memory.h"
#include "qos/modules/fs.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace qos::programs {

QOS_CALL Started start(const ::programs::IfNoFreeCore if_no_free_core, const std::string_view name,
	const std::span<const std::string_view> arguments, const Redirect &redirect)
{
	if (!detail::is_on_boot_processor()) {
		return detail::failed(run::Result::INVALID);
	}
	::fs::Entry file;
	if (!files::status(name, file) || file.type != ::fs::Type::REGULAR) {
		detail::print_line("No "sv, name);
		return detail::failed(run::Result::NO_FILE);
	}
	if ((file.flags & ::fs::EXECUTABLE) == 0) {
		detail::print_line(name, ": not executable"sv);
		return detail::failed(run::Result::NOT_EXECUTABLE);
	}
	tasks::free_ended();
	// a program that allows sharing goes to a shared core first, as a task
	auto *core = redirect.sharing != ::programs::Sharing::OWN_CORE ? detail::least_busy_shared() : nullptr;
	if (core == nullptr && redirect.sharing != ::programs::Sharing::ONLY) {
		core = if_no_free_core == ::programs::IfNoFreeCore::WAIT ? detail::claim_idle_waiting(redirect.sharing)
			: cpu::claim_idle(redirect.sharing);
	}
	detail::free_ended_programs();	// after the claim: also the one that just left core
	if (core == nullptr) {
		detail::print_line(name, cpu::ap_count() == 0
			? ": no processor runs programs (only the boot processor)"sv
			: redirect.sharing == ::programs::Sharing::ONLY && cpu::could_take(redirect.sharing)
			? ": its shared processors are full"sv
			: redirect.sharing == ::programs::Sharing::ONLY
			? ": no shared processor (it runs only on one)"sv
			: !cpu::could_take(redirect.sharing)
			? ": no unshared processor"sv
			: ": no free processor to run on"sv);
		return detail::failed(run::Result::NO_CORE);
	}
	const detail::DiskFiles disk;	// read straight into the program's pages
	// in the system's, the modules' or the daemons' clearance: only with a
	// valid signature (qos/kernel/signatures.h); else its libraries
	// checked if they are signed, for the privileged programs that share them
	const detail::SignedFiles files{disk, redirect.clearance <= signatures::HIGHEST_CHECKED_CLEARANCE
		? detail::SignedFiles::Need::SIGNED : detail::SignedFiles::Need::LIBRARIES_IF_SIGNED, name};
	const auto started = detail::load_and_start(*core, name, files, arguments, redirect);
	if (started.result != run::Result::STARTED && !core->shared) {
		cpu::release(*core);
	}
	return started;
}

QOS_CALL Started start_copy(const program::Program &original, const std::uintptr_t entry_point, const std::uintptr_t stack,
	const usermode::ThreadData thread_data, const ::programs::Sharing sharing)
{
		const auto *original_entry = detail::running_entry(original.number);
	if (original_entry == nullptr) {
		return detail::failed(run::Result::INVALID);
	}
	std::uint32_t family = 0;
	for (auto &entry : detail::entries) {
		family += detail::state_of(entry).load(std::memory_order_acquire) == detail::ProgramState::RUNNING
			&& entry.program.family == original.family ? 1 : 0;
	}
	if (family >= original.limits.programs.current) {
		return detail::failed(run::Result::OVER_LIMIT);
	}
	tasks::free_ended();
	detail::free_ended_programs();
	auto *entry = detail::take_entry();
	if (entry == nullptr) {
		return detail::failed(run::Result::LIST_FULL);
	}
	auto *core = sharing != ::programs::Sharing::OWN_CORE ? detail::least_busy_shared() : nullptr;
	if (core == nullptr && sharing != ::programs::Sharing::ONLY) {
		core = cpu::claim_idle(sharing);
	}
	if (core == nullptr) {
		return detail::failed(run::Result::NO_CORE);
	}
	const std::string_view name{original_entry->name, original_entry->name_length};
	const auto give_up = [core](const run::Result why) {
		if (!core->shared) {
			cpu::release(*core);
		}
		return detail::failed(why);
	};
	if (!usermode::prepare(core->number)) {
		return give_up(run::Result::NO_MEMORY);
	}
	program::Program copy;
	switch (program::copy(original, entry_point, stack, copy)) {
	case program::NotCopied::COPIED: break;
	case program::NotCopied::NO_MEMORY: return give_up(run::Result::NO_MEMORY);
	}
	copy.thread_data = thread_data;
	const auto inherit_mounts = symbols::find_export<::fs::inherit>();
	if (!detail::connect_channels(name, copy, {.parent = original.number}) || inherit_mounts == nullptr
		|| !inherit_mounts(copy.number, original.number)) {
		program::unload(copy);
		return give_up(run::Result::STREAMS);
	}
	const auto started = detail::start_in(*entry, *core, name, copy, {}, original_entry);
	return started.result == run::Result::STARTED ? started : give_up(started.result);
}

QOS_CALL std::uint32_t run(const ::programs::IfNoFreeCore if_no_free_core, const std::string_view name,
	const std::span<const std::string_view> arguments, const Redirect &redirect)
{
	return start(if_no_free_core, name, arguments, redirect).number;
}

QOS_CALL std::uint32_t clearance_of(const std::uint32_t number)
{
	const auto *entry = detail::running_entry(number);
	return entry != nullptr ? entry->program.clearance : ::programs::CLEARANCE_LOWEST;
}

QOS_CALL bool user_of(const std::uint32_t number, users::User &user)
{
	const SpinLock::Hold hold{users::lock};	// its own hold on it ends only after it isn't RUNNING
	const auto *entry = detail::running_entry(number);
	if (entry == nullptr) {
		return false;
	}
	user = users::retain_locked(entry->program.user);
	return true;
}

QOS_CALL program::Program *running(const std::uint32_t number)
{
	auto *entry = detail::running_entry(number);
	return entry != nullptr ? &entry->program : nullptr;
}

QOS_CALL bool may_act_on(const std::uint32_t caller, const std::uint32_t number)
{
	return caller != ::programs::NONE && (caller == number || detail::may_end(caller, number));
}

QOS_CALL run::EndResult end(const std::uint32_t caller, const std::uint32_t number)
{
	if (detail::running_entry(number) == nullptr) {
		return run::EndResult::NO_PROGRAM;
	}
	if (caller == ::programs::NONE || !detail::may_end(caller, number)) {
		return run::EndResult::NOT_ALLOWED;
	}
	for (auto &entry : detail::entries) {
		if (detail::state_of(entry).load(std::memory_order_acquire) == detail::ProgramState::RUNNING
			&& (entry.program.number == number || detail::is_started_from(entry.program.number, number))) {
			detail::ask_to_end(entry, usermode::ENDED_BY + usermode::SIGNAL_KILL);
		}
	}
	return run::EndResult::ENDING;
}

QOS_CALL void end_from_thread(const std::uint32_t exit_code)
{
	const auto *program = program::current();
	auto *entry = program != nullptr ? detail::running_entry(program->number) : nullptr;	// it runs as long as this thread does
	if (entry != nullptr) {
		detail::ask_to_end(*entry, exit_code);
	}
}

QOS_CALL std::uint32_t parent_of(const std::uint32_t number)
{
	const auto *entry = detail::running_entry(number);
	return entry != nullptr ? entry->program.parent : ::programs::NONE;
}

QOS_CALL std::uint32_t family_of(const std::uint32_t number)
{
	const auto *entry = detail::running_entry(number);
	return entry != nullptr ? entry->program.family : ::programs::NONE;
}

QOS_CALL run::Status status(const std::uint32_t number, std::uint32_t &exit_code)
{
	for (auto &entry : detail::entries) {
		const auto state = detail::state_of(entry).load(std::memory_order_acquire);
		if (state == detail::ProgramState::FREE || entry.program.number != number) {
			continue;
		}
		if (state == detail::ProgramState::RUNNING) {
			return run::Status::RUNNING;
		}
		exit_code = entry.exit_code;
		return run::Status::ENDED;
	}
	return run::Status::NO_PROGRAM;
}

QOS_CALL bool origin_of(const std::uint32_t number, ::programs::Origin &origin)
{
	for (auto &entry : detail::entries) {
		if (detail::state_of(entry).load(std::memory_order_acquire) == detail::ProgramState::FREE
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

QOS_CALL bool processors_of(const std::uint32_t number, const std::span<char> out)
{
	for (auto &entry : detail::entries) {
		if (detail::state_of(entry).load(std::memory_order_acquire) == detail::ProgramState::FREE
			|| entry.program.number != number) {
			continue;
		}
		for (std::uint32_t i = 0; i < out.size(); ++i) {
			out[i] = program::has_run_on(entry.program, i) ? 1 : 0;
		}
		return true;
	}
	return false;
}

QOS_CALL void set_command(const std::string_view command)
{
	const auto *program = program::current();
	auto *entry = program != nullptr ? detail::running_entry(program->number) : nullptr;
	if (entry != nullptr) {
		entry->command_length = 0;
		detail::add_to_command(*entry, command);
		entry->is_copy = false;
	}
}

QOS_CALL std::uint32_t places()
{
	return detail::entries.size();
}

QOS_CALL bool describe(const std::uint32_t index, ::programs::Info &info)
{
	auto *found = detail::entries.at(index);
	if (found == nullptr) {
		return false;
	}
	auto &entry = *found;
	const auto state = detail::state_of(entry).load(std::memory_order_acquire);
	if (state == detail::ProgramState::FREE) {
		return false;
	}
	info = ::programs::Info{};
	info.number = entry.program.number;
	info.state = state == detail::ProgramState::RUNNING ? ::programs::INFO_RUNNING : ::programs::INFO_ENDED;
	info.cpu = entry.cpu;
	info.exit_code = entry.exit_code;
	info.cycles = program::cycles_of(entry.program);
	info.heap_bytes = entry.program.heap_end - entry.program.heap_start;
	if (state == detail::ProgramState::RUNNING) {	// an ended one's space may be freed any moment
		const auto all = paging::count_user_pages(entry.program.space, 0, paging::KERNEL_AREA_START);	// above 4GB too, in 64-bit
		const auto stack = paging::count_user_pages(entry.program.space, program::LIBRARY_END, program::STACK_TOP);
		constexpr std::uint32_t MOST_PAGES = 0xFFFFFFFF / paging::PAGE_SIZE;	// that Info's 32 bits can say
		info.memory_bytes = std::min(all.own, MOST_PAGES) * paging::PAGE_SIZE;
		info.shared_bytes = std::min(all.shared, MOST_PAGES) * paging::PAGE_SIZE;
		info.stack_bytes = stack.own * paging::PAGE_SIZE;
	}
	info.name_length = entry.name_length < ::programs::INFO_NAME ? entry.name_length : ::programs::INFO_NAME;
	memcpy(info.name, entry.name, info.name_length);
	return true;
}

} // namespace qos::programs
