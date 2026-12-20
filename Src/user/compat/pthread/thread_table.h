#pragma once
// The threads libpthread started (thread_table.cpp): their records
// (libposix's thread_records.h), for pthread_join and the like to check a
// pthread_t, and for what goes over all of them (reaping detached threads,
// pthread_exit in the main thread, pthread_key_delete)
#include "../posix/threads/thread_records.h"

#include <pthread.h>

#include <cstdint>

namespace qos::pthread::thread_table {

// Put record into the table before its thread starts (it grows as needed);
// false if there is no memory for it
bool add(posix::thread_records::Record &record);

// Take it out again (its thread has ended, or never started)
void remove(posix::thread_records::Record &record);

// In a copy of the program (fork): record is the only thread's, the
// others' are out of the table (only the calling thread goes on in a
// copy). The table's lock may have been held by another thread when the
// copy was made: it is let go first.
void keep_only(posix::thread_records::Record &record);

// Whether thread names a record in the table (or the main thread's)
bool is_known(pthread_t thread);

// Every record in the table, through visit(record) (the table's lock held:
// visit may not add or remove)
void for_each(void (*visit)(posix::thread_records::Record &record, void *argument), void *argument);

// Records gathered in for_each, to act on after it (it holds the lock): a
// list that grows (malloc: libpthread is for C programs too)
class List {
public:
	List() = default;
	List(const List &) = delete;
	List &operator=(const List &) = delete;
	~List();

	// false if there is no memory for one more (it isn't in the list)
	bool push(posix::thread_records::Record &record);
	void pop();	// the last one pushed out again
	std::uint32_t size() const;
	posix::thread_records::Record &operator[](std::uint32_t index) const;
	void clear();

private:
	posix::thread_records::Record **items_ = nullptr;
	std::uint32_t count_ = 0;
	std::uint32_t capacity_ = 0;
};

} // namespace qos::pthread::thread_table
