// The threads' slots and waiters (see thread_table.h)
#include "thread_table.h"

#include <atomic>
#include <cstdint>

namespace qos::threads::detail {

constinit GrowingTable<Thread> table;
constinit SpinLock table_lock;
std::uint32_t last_id;
constinit GrowingTable<WordWaiter> word_waiters;
constinit GrowingTable<FlowWaiter> flow_waiters;
constinit SpinLock word_lock;

std::atomic_ref<State> state_of(Thread &thread)
{
	return std::atomic_ref<State>{thread.state};
}

bool is_ending(const program::Program &program)
{
	return __atomic_load_n(&program.is_ending, __ATOMIC_ACQUIRE) != 0;
}

FlowWaiter *own_flow_slot(const program::Program &program, const std::uint32_t thread)
{
	for (auto &slot : flow_waiters) {
		if (slot.program == &program && slot.thread == thread) {
			return &slot;
		}
	}
	return nullptr;
}

// Whether program runs as many threads as its RLIMIT_NTHR allows, its
// first included (table_lock held)
bool is_at_limit(const program::Program &program)
{
	std::uint64_t running = 1;
	for (const auto &thread : table) {
		running += thread.program == &program && (thread.state == State::STARTING || thread.state == State::RUNNING) ? 1 : 0;
	}
	return running >= program.limits.threads.current;
}

Thread *take_slot(program::Program &program)
{
	const SpinLock::Hold hold{table_lock};
	auto *thread = free_or_new(table, table_lock, [](const Thread &candidate) { return candidate.state == State::FREE; });
	if (thread == nullptr || is_ending(program) || is_at_limit(program)) {
		return nullptr;
	}
	*thread = Thread{};
	thread->state = State::STARTING;
	thread->id = ++last_id;
	thread->program = &program;
	return thread;
}

void free_slot(Thread &thread)
{
	const SpinLock::Hold hold{table_lock};
	thread = Thread{};
}

} // namespace qos::threads::detail
