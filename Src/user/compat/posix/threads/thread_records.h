#pragma once
// What libposix keeps per thread (threads.cpp; Docs/Threads.md), and which
// thread runs: a thread-local pointer to its record (GS, the runtime's
// thread_storage.h), set by the thread first thing (become()); none in the
// main thread. libpthread keeps the records of the threads it started
// (Src/user/compat/pthread/thread_table.h).
#include <pthread.h>

#include <cstddef>
#include <cstdint>

namespace qos::posix::thread_records {

struct Record {
	void *(*start)(void *);
	void *argument;
	void *result;			// pthread_exit's, for pthread_join
	std::uint32_t kernel_id;	// threads::start's (MAIN for the main thread)
	std::uintptr_t stack_top;	// threads::allocate_stack's; 0 for the main thread
	std::uintptr_t thread_pointer;	// its block of thread-local storage (at the stack's top)
	std::uint32_t is_detached;	// atomic
	std::uint32_t has_exited;	// atomic: pthread_exit ran (its stack still in use until the kernel says it ended)
	const void *values[PTHREAD_KEYS_MAX];	// pthread_setspecific's
	char name[16];			// pthread_setname_np's (Linux's limit, with the '\0')
};

// The record of the calling thread
Record &current();

// record is the calling thread's from now on: its first act, after
// thread_storage::use()
void become(Record &record);

// The main thread's record
Record &main_thread();

} // namespace qos::posix::thread_records
