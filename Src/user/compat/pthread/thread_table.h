#pragma once
// The threads libpthread started (thread_table.cpp): their records
// (libposix's thread_records.h), for pthread_join and the like to check a
// pthread_t, and for what goes over all of them (reaping detached threads,
// pthread_exit in the main thread, pthread_key_delete)
#include "../posix/thread_records.h"

#include <pthread.h>

#include <cstdint>

namespace qos::pthread::thread_table {

constexpr std::uint32_t MAX_THREADS = 64;	// as QKernel's threads (qos/kernel/threads.h)

// Put record into the table before its thread starts; false if the table
// is full
bool add(posix::thread_records::Record &record);

// Take it out again (its thread has ended, or never started)
void remove(posix::thread_records::Record &record);

// Whether thread names a record in the table (or the main thread's)
bool is_known(pthread_t thread);

// Every record in the table, through visit(record) (the table's lock held:
// visit may not add or remove)
void for_each(void (*visit)(posix::thread_records::Record &record, void *argument), void *argument);

} // namespace qos::pthread::thread_table
