#pragma once
// What libposix keeps per thread (threads.cpp; Docs/Threads.md), and which
// thread runs: a thread-local pointer to its record (GS, the runtime's
// thread_storage.h), set by the thread first thing (become()); none in the
// main thread. The table holds the records of the threads libpthread
// started, for join and the reaper.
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
	int error;			// its errno (the main thread uses the global one)
	const void *values[PTHREAD_KEYS_MAX];	// pthread_setspecific's
	char name[16];			// pthread_setname_np's (Linux's limit, with the '\0')
};

constexpr std::uint32_t MAX_RECORDS = 64;	// as QKernel's threads (qos/kernel/threads.h)

// The record of the calling thread
Record &current();

// record is the calling thread's from now on: its first act, after
// thread_storage::use()
void become(Record &record);

// The main thread's record
Record &main_thread();

// Put record into the table before its thread starts; false if the table
// is full
bool add(Record &record);

// Take it out again (its thread has ended, or never started)
void remove(Record &record);

// Whether thread names a record in the table (or the main thread's)
bool is_known(pthread_t thread);

// Every record in the table, through visit(record) (the table's lock held:
// visit may not add or remove)
void for_each(void (*visit)(Record &record, void *argument), void *argument);

} // namespace qos::posix::thread_records
