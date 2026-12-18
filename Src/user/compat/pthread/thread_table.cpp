// The threads libpthread started (thread_table.h)
#include "thread_table.h"

#include "../posix/waiting.h"

namespace qos::pthread::thread_table::detail {

namespace thread_records = qos::posix::thread_records;

constinit thread_records::Record *records[MAX_THREADS] = {};	// nullptr: unused
constinit std::uint32_t lock = 0;

} // namespace qos::pthread::thread_table::detail

namespace qos::pthread::thread_table {

namespace waiting = qos::posix::waiting;

bool add(posix::thread_records::Record &record)
{
	const waiting::Hold hold{detail::lock};
	for (auto *&entry : detail::records) {
		if (entry == nullptr) {
			entry = &record;
			return true;
		}
	}
	return false;
}

void remove(posix::thread_records::Record &record)
{
	const waiting::Hold hold{detail::lock};
	for (auto *&entry : detail::records) {
		if (entry == &record) {
			entry = nullptr;
		}
	}
}

bool is_known(const pthread_t thread)
{
	if (thread == reinterpret_cast<pthread_t>(&posix::thread_records::main_thread())) {
		return true;
	}
	const waiting::Hold hold{detail::lock};
	for (auto *const entry : detail::records) {
		if (entry != nullptr && reinterpret_cast<pthread_t>(entry) == thread) {
			return true;
		}
	}
	return false;
}

void for_each(void (*const visit)(posix::thread_records::Record &record, void *argument), void *const argument)
{
	const waiting::Hold hold{detail::lock};
	for (auto *const entry : detail::records) {
		if (entry != nullptr) {
			visit(*entry, argument);
		}
	}
}

} // namespace qos::pthread::thread_table
