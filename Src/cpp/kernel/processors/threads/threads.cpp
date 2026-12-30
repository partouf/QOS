// Threads in programs (see qos/kernel/threads.h, Docs/Threads.md); the slots and waiters
// (detail/thread_table) and placing a thread (detail/placement) apart
#include "detail/placement.h"
#include "detail/thread_table.h"

#include "qos/kernel/threads.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/growing_table.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/tasks.h"
#include "qos/kernel/topology.h"
#include "qos/kernel/usermode.h"
#include "qos/abi/module_api.h"
#include "qos/memory.h"
#include "qos/spinlock.h"

#include <atomic>
#include <cstdint>

namespace qos::threads::detail {

constexpr std::uint32_t UNMET = 0xFFFFFFFE;	// placement: what was asked for isn't free now
constexpr std::uint32_t REST_MICROSECONDS = 1000;	// between looks while waiting
// The thread's first frame: as if its function had been called from
// threads::exit's trampoline with the argument (32-bit: return address,
// argument, 0 as exit's argument; 64-bit: return address 8 above a 16-byte
// boundary, the argument, which usermode's entry also puts into RDI, and a
// return into the stub that calls exit with 0)
#if defined(__x86_64__)
constexpr std::uint32_t FIRST_FRAME_BYTES = 24;
#else
constexpr std::uint32_t FIRST_FRAME_BYTES = 20;
#endif

// What its core runs: the thread in ring 3 until it ends (not at all if
// its program is asked to end before it began: end_all's IPI couldn't have
// found it in ring 3), then wake whoever waits for that
QOS_CALL void run_thread(void *argument)
{
	auto &thread = *static_cast<Thread *>(argument);
	auto &program = *thread.program;
	std::uint32_t exit_value = usermode::ENDED_BY + usermode::SIGNAL_KILL;
	if (!is_ending(program)) {	// asked after this: the IPI comes as it enters ring 3 (interrupts on there)
		auto *const before = swap_running(&thread);
		exit_value = program::run_from(program, thread.entry, thread.user_stack_top, thread.thread_base);
		swap_running(before);
	}
	const SpinLock::Hold hold{table_lock};
	thread.exit_value = exit_value;
	state_of(thread).store(State::ENDED, std::memory_order_release);
	if (thread.joiner != nullptr) {
		tasks::wake(*thread.joiner);
		thread.joiner = nullptr;
	}
	if (program.threads_ended != nullptr) {
		tasks::wake(*program.threads_ended);
		program.threads_ended = nullptr;
	}
}

// The trampoline of threads::exit: where a returning thread function goes
// (64-bit: the stub before it that calls it with 0)
std::uintptr_t exit_trampoline()
{
	static constexpr auto NAME = module_api::mangled_name<::threads::exit>();
	const auto id = symbols::lookup(NAME.view());
#if defined(__x86_64__)
	return id != symbols::NONE ? symbols::return_with_zero_to(id) : 0;
#else
	return id != symbols::NONE ? symbols::trampoline_address(id) : 0;
#endif
}

// On the boot processor, as the calling program (forwarded_calls::call,
// its space active): check, place and start; the id, ::threads::FAILED or
// UNMET
QOS_CALL std::uint32_t place_and_start(void *argument)
{
	const auto &placement = *static_cast<const Placement *>(argument);
	const auto &request = placement.request;
	auto *program = program::caller();
	const auto first_frame = request.stack_top - FIRST_FRAME_BYTES;
	const auto trampoline = exit_trampoline();
	if (program == nullptr || placement.caller_cpu >= cpu::count() || trampoline == 0
		|| request.stack_top % 16 != 0 || request.stack_top < FIRST_FRAME_BYTES
		|| !paging::user_writable(first_frame, FIRST_FRAME_BYTES) || !paging::user_readable(request.entry, 1)) {
		return ::threads::FAILED;
	}
	auto *thread = take_slot(*program);
	if (thread == nullptr) {
		return ::threads::FAILED;
	}
	tasks::free_ended();	// the stacks of tasks that ended: room for this one
	auto place = place_as_asked(request, cpu::get(placement.caller_cpu));
	if (place.core == nullptr && request.if_unmet == ::threads::IfUnmet::START_ANYWAY) {
		place = place_anywhere(request);
	}
	if (place.core == nullptr) {
		free_slot(*thread);
		return request.if_unmet == ::threads::IfUnmet::START_ANYWAY ? ::threads::FAILED : UNMET;
	}
#if defined(__x86_64__)
	poke<std::uintptr_t>(first_frame, trampoline);
	poke<std::uintptr_t>(first_frame + 8, request.argument);
	poke<std::uintptr_t>(first_frame + 16, 0);
#else
	poke<std::uint32_t>(first_frame, static_cast<std::uint32_t>(trampoline));
	poke<std::uint32_t>(first_frame + 4, static_cast<std::uint32_t>(request.argument));
	poke<std::uint32_t>(first_frame + 8, 0);
#endif
	thread->entry = request.entry;
	thread->argument = request.argument;
	thread->user_stack_top = first_frame;
	thread->thread_base = request.thread_base;
	thread->cpu = place.core->number;
	const auto id = thread->id;	// before it is handed over: the slot may be joined and reused after
	const bool prepared = usermode::prepare(place.core->number);
	if (place.is_shared) {
		state_of(*thread).store(State::RUNNING, std::memory_order_release);
		if (!prepared || !tasks::add(*place.core, run_thread, thread)) {
			free_slot(*thread);
			return ::threads::FAILED;
		}
		return id;
	}
	if (!prepared) {
		cpu::release(*place.core);
		free_slot(*thread);
		return ::threads::FAILED;
	}
	state_of(*thread).store(State::RUNNING, std::memory_order_release);
	cpu::run_on(*place.core, run_thread, thread);
	return id;
}

// join() and try_join(): wait (or not) for thread id of the program
// running here to end, collect its exit value and free its slot
bool join_thread(const std::uint32_t id, std::uint32_t &exit_value, const bool wait)
{
	auto *program = program::caller();
	if (program == nullptr || id == ::threads::MAIN || id == current_id()) {
		return false;	// joining itself would wait for good
	}
	tasks::Waiter waiter;
	for (;;) {
		{
			const SpinLock::Hold hold{table_lock};
			Thread *found = nullptr;
			for (auto &thread : table) {
				if (thread.state != State::FREE && thread.id == id && thread.program == program) {
					found = &thread;
				}
			}
			if (found == nullptr || (found->joiner != nullptr && found->joiner != &waiter)) {
				return false;	// none, or another join() waits for it
			}
			if (found->state == State::ENDED) {
				exit_value = found->exit_value;
				*found = Thread{};
				return true;
			}
			if (!wait || is_ending(*program)) {
				if (found->joiner == &waiter) {
					found->joiner = nullptr;
				}
				return false;
			}
			tasks::prepare(waiter);
			found->joiner = &waiter;	// the thread's end (or end_all) wakes it and forgets it
		}
		tasks::wait(waiter);
	}
}

} // namespace qos::threads::detail

namespace qos::threads {

QOS_CALL std::uint32_t start(const Request &request)
{
	const auto *program = program::current();
	const auto *self = cpu::current();
	if (program == nullptr || self == nullptr) {
		return ::threads::FAILED;
	}
	detail::Placement placement{request, self->number};
	for (;;) {
		const auto result = forwarded_calls::call(detail::place_and_start, &placement);
		if (result != detail::UNMET) {
			return result;
		}
		if (request.if_unmet != ::threads::IfUnmet::WAIT || detail::is_ending(*program)) {
			return ::threads::FAILED;
		}
		tasks::rest(detail::REST_MICROSECONDS);
	}
}

QOS_CALL bool join(const std::uint32_t id, std::uint32_t &exit_value)
{
	return detail::join_thread(id, exit_value, true);
}

QOS_CALL bool try_join(const std::uint32_t id, std::uint32_t &exit_value)
{
	return detail::join_thread(id, exit_value, false);
}

QOS_CALL ::threads::WaitResult wait_while(const std::uintptr_t address, const std::uint32_t expected,
	const std::uint32_t timeout_microseconds)
{
	auto *program = program::caller();
	if (program == nullptr || address % sizeof(std::uint32_t) != 0
		|| !paging::user_readable(address, sizeof(std::uint32_t))) {
		return ::threads::WaitResult::FAILED;
	}
	tasks::Waiter waiter;
	detail::WordWaiter *slot = nullptr;
	{
		const SpinLock::Hold hold{detail::word_lock};
		slot = detail::free_or_new(detail::word_waiters, detail::word_lock,
			[](const detail::WordWaiter &candidate) { return candidate.waiter == nullptr; });
		if (slot == nullptr || detail::is_ending(*program)) {
			return ::threads::WaitResult::FAILED;
		}
		if (*reinterpret_cast<const volatile std::uint32_t *>(address) != expected) {
			return ::threads::WaitResult::CHANGED;
		}
		tasks::prepare(waiter);
		*slot = detail::WordWaiter{program, address, &waiter};	// wake_waiting (or end_all) wakes it and frees the slot
	}
	if (timeout_microseconds == 0) {
		tasks::wait(waiter);
		return ::threads::WaitResult::WOKEN;
	}
	if (tasks::wait_for(waiter, timeout_microseconds)) {
		return ::threads::WaitResult::WOKEN;
	}
	const SpinLock::Hold hold{detail::word_lock};
	if (slot->waiter != &waiter) {
		return ::threads::WaitResult::WOKEN;	// woken as the time ran out: it counted as woken there
	}
	*slot = detail::WordWaiter{};
	return ::threads::WaitResult::TIMED_OUT;
}

QOS_CALL std::uint32_t wake_waiting(const std::uintptr_t address, const std::uint32_t count)
{
	const auto *program = program::caller();
	if (program == nullptr) {
		return 0;
	}
	std::uint32_t woken = 0;
	const SpinLock::Hold hold{detail::word_lock};
	for (auto &slot : detail::word_waiters) {
		if (woken == count) {
			break;
		}
		if (slot.waiter != nullptr && slot.program == program && slot.address == address) {
			tasks::wake(*slot.waiter);
			slot = detail::WordWaiter{};
			++woken;
		}
	}
	return woken;
}

QOS_CALL bool prepare_wake(const std::uint32_t mailbox)
{
	auto *program = program::caller();
	if (program == nullptr) {
		return false;	// the kernel's own work: nothing to block
	}
	const auto thread = current_id();
	const SpinLock::Hold hold{detail::word_lock};
	auto *slot = detail::own_flow_slot(*program, thread);
	if (slot == nullptr) {
		slot = detail::free_or_new(detail::flow_waiters, detail::word_lock,
			[](const detail::FlowWaiter &candidate) { return candidate.program == nullptr; });
	}
	if (slot == nullptr || detail::is_ending(*program)) {
		return false;
	}
	*slot = detail::FlowWaiter{program, program->number, thread, mailbox, {}};
	tasks::prepare(slot->waiter);	// a wake() from now on counts, also one before wait_for_wake
	return true;
}

QOS_CALL ::threads::WaitResult wait_for_wake(const std::uint32_t timeout_microseconds)
{
	auto *program = program::caller();
	if (program == nullptr) {
		return ::threads::WaitResult::FAILED;
	}
	detail::FlowWaiter *slot = nullptr;
	{
		const SpinLock::Hold hold{detail::word_lock};
		slot = detail::own_flow_slot(*program, current_id());
	}
	if (slot == nullptr) {
		return ::threads::WaitResult::FAILED;
	}
	// the slot stays this flow's (only it frees it): its waiter outside the lock
	bool is_woken = true;
	if (timeout_microseconds == 0) {
		tasks::wait(slot->waiter);
	} else {
		is_woken = tasks::wait_for(slot->waiter, timeout_microseconds);
	}
	const SpinLock::Hold hold{detail::word_lock};
	*slot = detail::FlowWaiter{};	// a wake() after this finds nothing
	return is_woken ? ::threads::WaitResult::WOKEN : ::threads::WaitResult::TIMED_OUT;
}

QOS_CALL void cancel_wake()
{
	auto *program = program::caller();
	if (program == nullptr) {
		return;
	}
	const auto thread = current_id();
	const SpinLock::Hold hold{detail::word_lock};
	if (auto *slot = detail::own_flow_slot(*program, thread)) {
		*slot = detail::FlowWaiter{};
	}
}

QOS_CALL bool wake(const std::uint32_t program_number, const std::uint32_t thread)
{
	const SpinLock::Hold hold{detail::word_lock};
	for (auto &slot : detail::flow_waiters) {
		if (slot.program != nullptr && slot.program_number == program_number && slot.thread == thread) {
			tasks::wake(slot.waiter);
			return true;
		}
	}
	return false;
}

QOS_CALL void wake_for_mailbox(const std::uint32_t mailbox)
{
	const SpinLock::Hold hold{detail::word_lock};
	for (auto &slot : detail::flow_waiters) {
		if (slot.program != nullptr && slot.mailbox == mailbox) {
			tasks::wake(slot.waiter);
		}
	}
}

QOS_CALL std::uint32_t current_id()
{
	const auto *self = cpu::current();
	const auto *thread = self != nullptr ? self->running_thread : nullptr;
	return thread != nullptr ? thread->id : ::threads::MAIN;
}

QOS_CALL std::optional<Seen> seen(const std::uint32_t program_number, std::uint32_t index)
{
	const SpinLock::Hold hold{detail::table_lock};
	for (const auto &thread : detail::table) {
		if (thread.program == nullptr || thread.program->number != program_number
			|| (thread.state != State::RUNNING && thread.state != State::ENDED)) {
			continue;
		}
		if (index-- == 0) {
			return Seen{thread.id, thread.cpu, thread.state};
		}
	}
	return std::nullopt;
}

QOS_CALL bool has_threads(const program::Program &program)
{
	const SpinLock::Hold hold{detail::table_lock};
	for (const auto &thread : detail::table) {
		if (thread.program == &program && (thread.state == State::STARTING || thread.state == State::RUNNING)) {
			return true;
		}
	}
	return false;
}

QOS_CALL Thread *swap_running(Thread *const thread)
{
	auto &slot = cpu::here().running_thread;
	auto *const old = slot;
	slot = thread;
	return old;
}

QOS_CALL void ask_to_end(program::Program &program, const std::uint32_t exit_code)
{
	const SpinLock::Hold hold{detail::table_lock};	// no thread starts after this, no join() waits after this
	if (!detail::is_ending(program)) {
		program.ending_code = exit_code;
		__atomic_store_n(&program.is_ending, 1u, __ATOMIC_RELEASE);
	}
	for (auto &thread : detail::table) {
		if (thread.state == State::FREE || thread.program != &program) {
			continue;
		}
		if (thread.joiner != nullptr) {
			tasks::wake(*thread.joiner);
			thread.joiner = nullptr;
		}
		if (thread.state == State::RUNNING) {
			// in ring 3 it ends at once; in a call, on its way out of it
			apic::send_ipi(cpu::get(thread.cpu).apic_id, apic::END_VECTOR);
		}
	}
	const SpinLock::Hold words{detail::word_lock};	// wait_while()s give up: is_ending is set
	for (auto &slot : detail::word_waiters) {
		if (slot.waiter != nullptr && slot.program == &program) {
			tasks::wake(*slot.waiter);
			slot = detail::WordWaiter{};
		}
	}
	for (auto &slot : detail::flow_waiters) {
		if (slot.program == &program) {
			tasks::wake(slot.waiter);	// its own flow frees the slot, on its way out of the call
		}
	}
}

QOS_CALL void end_all(program::Program &program)
{
	ask_to_end(program, usermode::ENDED_BY + usermode::SIGNAL_KILL);
	tasks::Waiter waiter;
	for (;;) {
		{
			const SpinLock::Hold hold{detail::table_lock};
			bool is_any_left = false;
			for (auto &thread : detail::table) {
				is_any_left = is_any_left || (thread.program == &program
					&& (thread.state == State::STARTING || thread.state == State::RUNNING));
			}
			if (!is_any_left) {
				program.threads_ended = nullptr;
				for (auto &thread : detail::table) {
					if (thread.state != State::FREE && thread.program == &program) {
						thread = Thread{};
					}
				}
				// a flow that ended between prepare_wake and wait_for_wake
				// left its slot: no flow of the program is left to free it
				const SpinLock::Hold words{detail::word_lock};
				for (auto &slot : detail::flow_waiters) {
					if (slot.program == &program) {
						slot = detail::FlowWaiter{};
					}
				}
				return;
			}
			tasks::prepare(waiter);
			program.threads_ended = &waiter;	// each thread's end wakes it
		}
		tasks::wait(waiter);
	}
}

} // namespace qos::threads
