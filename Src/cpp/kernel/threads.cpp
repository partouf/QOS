// Threads in programs (see qos/kernel/threads.h, Docs/Threads.md)
#include "qos/kernel/threads.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/forwarded_calls.h"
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
// Below the thread's stack top: the return address (threads::exit's
// trampoline), the argument (16-byte aligned, as the i386 System V ABI
// wants it at a call) and the exit value threads::exit then reads
constexpr std::uint32_t FIRST_FRAME_BYTES = 20;

constinit Thread table[MAX_THREADS] = {};
constinit SpinLock table_lock;	// the slots' states and ids, Program::is_ending against new threads
std::uint32_t last_id;

std::atomic_ref<State> state_of(Thread &thread)
{
	return std::atomic_ref<State>{thread.state};
}

bool is_ending(const program::Program &program)
{
	return __atomic_load_n(&program.is_ending, __ATOMIC_ACQUIRE) != 0;
}

// What the program asked for, and where it was asked (the boot processor
// places it)
struct Placement {
	Request request;
	std::uint32_t caller_cpu;
};

// Where a thread goes: a shared core (as a task) or one claimed for it alone
struct Place {
	cpu::Cpu *core;
	bool is_shared;
};

bool is_same(const std::uint32_t a, const std::uint32_t b)
{
	return a != topology::NONE && a == b;
}

// How near candidate is to near: 3 an SMT sibling, 2 the same L2, 1 the
// same L3, 0 nothing shared
std::uint32_t nearness(const cpu::Cpu &candidate, const cpu::Cpu &near)
{
	const auto &a = candidate.place;
	const auto &b = near.place;
	return a.core_id() == b.core_id() ? 3 : is_same(a.l2_id(), b.l2_id()) ? 2 : is_same(a.l3_id(), b.l3_id()) ? 1 : 0;
}

// The shared core with the fewest tasks and room for one more (only that
// one, if given); nullptr if none
cpu::Cpu *least_busy_shared(const cpu::Cpu *only)
{
	cpu::Cpu *best = nullptr;
	for (std::uint32_t i = 1; i < cpu::count(); ++i) {
		auto &core = cpu::get(i);
		if ((only == nullptr || &core == only) && core.shared && core.state == cpu::State::RUNNING
			&& tasks::count(core) < tasks::MAX_TASKS && (best == nullptr || tasks::count(core) < tasks::count(*best))) {
			best = &core;
		}
	}
	return best;
}

// Claim a free unshared core: the nearest to near (OFTEN: only one that
// shares something with it, nearest first) or the farthest (RARELY: any,
// farthest first); nullptr if none
cpu::Cpu *claim_core(const cpu::Cpu &near, const ::threads::SharedMemory shared_memory)
{
	constexpr std::uint32_t NEAREST = 3;
	const bool wants_near = shared_memory == ::threads::SharedMemory::OFTEN;
	for (std::uint32_t step = 0; step <= NEAREST; ++step) {
		const auto wanted = wants_near ? NEAREST - step : step;
		if (wants_near && wanted == 0) {
			break;
		}
		for (std::uint32_t i = 1; i < cpu::count(); ++i) {
			auto &core = cpu::get(i);
			if (&core != &near && nearness(core, near) == wanted && cpu::claim(core)) {
				return &core;
			}
		}
	}
	return nullptr;
}

// Where the thread can go as asked (Docs/Threads.md, "Decided: placement");
// core nullptr if that isn't free now
Place place_as_asked(const Request &request, cpu::Cpu &caller)
{
	if (request.work == ::threads::Work::HEAVY) {
		return Place{claim_core(caller, request.shared_memory), false};
	}
	const bool near = request.shared_memory == ::threads::SharedMemory::OFTEN;
	return Place{least_busy_shared(near ? &caller : nullptr), true};	// OFTEN: the caller's own core, if it is shared
}

// Anywhere there's room: a core of its own first if it computes, a shared
// core first if it mostly waits
Place place_anywhere(const Request &request)
{
	auto *own = request.work == ::threads::Work::HEAVY ? cpu::claim_idle(::programs::Sharing::OWN_CORE) : nullptr;
	if (own != nullptr) {
		return Place{own, false};
	}
	auto *shared = least_busy_shared(nullptr);
	if (shared != nullptr) {
		return Place{shared, true};
	}
	return Place{cpu::claim_idle(::programs::Sharing::OWN_CORE), false};
}

// A free slot taken for program (STARTING, with the next id), nullptr if
// the table is full or the program is ending
Thread *take_slot(program::Program &program)
{
	const SpinLock::Hold hold{table_lock};
	if (is_ending(program)) {
		return nullptr;
	}
	for (auto &thread : table) {
		if (thread.state == State::FREE) {
			thread = Thread{};
			thread.state = State::STARTING;
			thread.id = ++last_id;
			thread.program = &program;
			return &thread;
		}
	}
	return nullptr;
}

void free_slot(Thread &thread)
{
	const SpinLock::Hold hold{table_lock};
	thread = Thread{};
}

// What its core runs: the thread in ring 3 until it ends
QOS_CALL void run_thread(void *argument)
{
	auto &thread = *static_cast<Thread *>(argument);
	thread.exit_value = program::run_from(*thread.program, thread.entry, thread.user_stack_top);
	state_of(thread).store(State::ENDED, std::memory_order_release);
}

// The trampoline of threads::exit: where a returning thread function goes
std::uintptr_t exit_trampoline()
{
	static constexpr auto NAME = module_api::mangled_name<::threads::exit>();
	const auto id = symbols::lookup(NAME.view());
	return id != symbols::NONE ? symbols::trampoline_address(id) : 0;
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
	poke<std::uint32_t>(first_frame, static_cast<std::uint32_t>(trampoline));
	poke<std::uint32_t>(first_frame + 4, static_cast<std::uint32_t>(request.argument));
	poke<std::uint32_t>(first_frame + 8, 0);
	thread->entry = request.entry;
	thread->argument = request.argument;
	thread->user_stack_top = first_frame;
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
	auto *program = program::caller();
	if (program == nullptr || id == 0) {
		return false;
	}
	for (;;) {
		{
			const SpinLock::Hold hold{detail::table_lock};
			Thread *found = nullptr;
			for (auto &thread : detail::table) {
				if (thread.state != State::FREE && thread.id == id && thread.program == program) {
					found = &thread;
				}
			}
			if (found == nullptr) {
				return false;
			}
			if (detail::state_of(*found).load(std::memory_order_acquire) == State::ENDED) {
				exit_value = found->exit_value;
				*found = Thread{};
				return true;
			}
		}
		if (detail::is_ending(*program)) {
			return false;
		}
		tasks::rest(detail::REST_MICROSECONDS);
	}
}

QOS_CALL void end_all(program::Program &program)
{
	{
		const SpinLock::Hold hold{detail::table_lock};	// no thread starts after this
		__atomic_store_n(&program.is_ending, 1u, __ATOMIC_RELEASE);
	}
	for (;;) {
		bool is_any_left = false;
		for (auto &thread : detail::table) {
			const auto state = detail::state_of(thread).load(std::memory_order_acquire);
			is_any_left = is_any_left
				|| (thread.program == &program && (state == State::STARTING || state == State::RUNNING));
		}
		if (!is_any_left) {
			break;
		}
		tasks::rest(detail::REST_MICROSECONDS);
	}
	const SpinLock::Hold hold{detail::table_lock};
	for (auto &thread : detail::table) {
		if (thread.state != State::FREE && thread.program == &program) {
			thread = Thread{};
		}
	}
}

} // namespace qos::threads
