// What libposix keeps per thread (see thread_records.h)
#include "thread_records.h"

#include "waiting.h"

#include <cstdint>

namespace qos::posix::thread_records {

namespace detail {

constinit Record *records[MAX_RECORDS] = {};	// nullptr: unused
constinit std::uint32_t table_lock = 0;		// for the table (current() needs none)
constinit Record main_record = {};
constinit thread_local Record *current_record = nullptr;	// nullptr: the main thread

} // namespace detail

Record &current()
{
	auto *const record = detail::current_record;
	return record != nullptr ? *record : detail::main_record;
}

void become(Record &record)
{
	detail::current_record = &record;
}

Record &main_thread()
{
	return detail::main_record;
}

bool add(Record &record)
{
	const waiting::Hold hold{detail::table_lock};
	for (auto *&entry : detail::records) {
		if (entry == nullptr) {
			entry = &record;
			return true;
		}
	}
	return false;
}

void remove(Record &record)
{
	const waiting::Hold hold{detail::table_lock};
	for (auto *&entry : detail::records) {
		if (entry == &record) {
			entry = nullptr;
		}
	}
}

bool is_known(const pthread_t thread)
{
	if (thread == reinterpret_cast<pthread_t>(&detail::main_record)) {
		return true;
	}
	const waiting::Hold hold{detail::table_lock};
	for (auto *const entry : detail::records) {
		if (entry != nullptr && reinterpret_cast<pthread_t>(entry) == thread) {
			return true;
		}
	}
	return false;
}

void for_each(void (*const visit)(Record &record, void *argument), void *const argument)
{
	const waiting::Hold hold{detail::table_lock};
	for (auto *const entry : detail::records) {
		if (entry != nullptr) {
			visit(*entry, argument);
		}
	}
}

} // namespace qos::posix::thread_records
