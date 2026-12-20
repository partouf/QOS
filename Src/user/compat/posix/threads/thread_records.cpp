// What libposix keeps per thread (see thread_records.h)
#include "threads/thread_records.h"

namespace qos::posix::thread_records {

namespace detail {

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

} // namespace qos::posix::thread_records
