#pragma once
// What libposix keeps per thread (threads.cpp; Docs/Threads.md), and which
// thread runs: found from the stack pointer, without a kernel call (errno
// and pthread_self are asked often). A thread libposix started runs on a
// stack it asked the kernel for (threads::allocate_stack), whose range is
// in a table; a stack pointer in no range is the main thread's (its stack
// is the program's, below qos::program::STACK_TOP).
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
	std::uintptr_t stack_low;
	std::uintptr_t stack_high;
	std::uint32_t is_detached;	// atomic
	std::uint32_t has_exited;	// atomic: pthread_exit ran (its stack still in use until the kernel says it ended)
	int error;			// its errno (the main thread uses the global one)
	const void *values[PTHREAD_KEYS_MAX];	// pthread_setspecific's
	char name[16];			// pthread_setname_np's (Linux's limit, with the '\0')
};

constexpr std::uint32_t MAX_RECORDS = 64;	// as QKernel's threads (qos/kernel/threads.h)

// The record of the calling thread
Record &current();

// The main thread's record
Record &main_thread();

// Put record (its stack range set) into the table before its thread
// starts, so the thread finds itself from its first instruction; false if
// the table is full
bool add(Record &record);

// Take it out again (its thread has ended, or never started)
void remove(Record &record);

// Whether thread names a record in the table (or the main thread's)
bool is_known(pthread_t thread);

// Every record in the table, through visit(record) (the table's lock held:
// visit may not add or remove)
void for_each(void (*visit)(Record &record, void *argument), void *argument);

} // namespace qos::posix::thread_records
