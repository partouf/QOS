// The threads' slots and the flows waiting in wait_while() and for a
// module's wake (thread_table.cpp); the public functions in threads.cpp use
// them too, under their locks
#pragma once

#include "qos/kernel/growing_table.h"
#include "qos/kernel/program.h"
#include "qos/kernel/tasks.h"
#include "qos/kernel/threads.h"
#include "qos/spinlock.h"

#include <atomic>
#include <cstdint>

namespace qos::threads::detail {

// Every thread's slot (qos/kernel/growing_table.h: as many as were in use
// at once, free ones reused)
extern GrowingTable<Thread> table;
extern SpinLock table_lock;	// the slots' states and ids, Program::is_ending against new threads

// Flows waiting in wait_while(): every thread and each program's main
// thread wait at most once at a time
struct WordWaiter {
	program::Program *program;	// the address is in its space
	std::uintptr_t address;
	tasks::Waiter *waiter;		// nullptr: a free slot
};
// Flows a module wakes (prepare_wake, wait_for_wake, wake): one each at
// most, the waiter in the slot (it outlives the module calls between
// prepare_wake and wait_for_wake); a slot is freed by its own flow, or when
// its program has ended (end_all)
struct FlowWaiter {
	program::Program *program;	// nullptr: a free slot
	std::uint32_t program_number;	// with thread: who wake() names
	std::uint32_t thread;		// threads::current_id(): MAIN in a program's first thread
	std::uint32_t mailbox;		// an event in it wakes the flow too (wake_for_mailbox); events::NONE: none
	tasks::Waiter waiter;
};
extern GrowingTable<WordWaiter> word_waiters;
extern GrowingTable<FlowWaiter> flow_waiters;
extern SpinLock word_lock;	// word_waiters, flow_waiters; the word's compare in wait_while (taken after table_lock, never before)

// A free slot of table (is_free), a new one appended if there is none;
// nullptr if the heap is full. Called and returns with lock held; let go
// while the heap is asked.
template <typename Item, typename IsFree>
Item *free_or_new(GrowingTable<Item> &table, SpinLock &lock, const IsFree is_free)
{
	for (auto &item : table) {
		if (is_free(item)) {
			return &item;
		}
	}
	lock.unlock();
	auto *made = table.make();
	lock.lock();
	if (made == nullptr) {
		return nullptr;
	}
	table.append(*made);	// free (Item{}): taken now, or by the next to look
	return &made->item;
}

std::atomic_ref<State> state_of(Thread &thread);

bool is_ending(const program::Program &program);

// The calling flow's slot in flow_waiters, nullptr if it has none (word_lock held)
FlowWaiter *own_flow_slot(const program::Program &program, std::uint32_t thread);

// A free slot taken for program (STARTING, with the next id), nullptr if
// the heap is full, the program is ending or at its thread limit
Thread *take_slot(program::Program &program);

void free_slot(Thread &thread);

} // namespace qos::threads::detail
