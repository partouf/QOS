// The threads libpthread started (thread_table.h)
#include "thread_table.h"

#include "../posix/threads/waiting.h"

#include <cstdlib>

namespace qos::pthread::thread_table::detail {

namespace thread_records = qos::posix::thread_records;

constexpr std::uint32_t FIRST_CAPACITY = 16;

// The records (nullptr: unused), as many places as were in use at once
constinit thread_records::Record **records = nullptr;
constinit std::uint32_t capacity = 0;
constinit std::uint32_t lock = 0;

// Room for at least one more than capacity in *items (realloc: the old
// list is kept if there is no memory)
bool grow(thread_records::Record **&items, std::uint32_t &places)
{
	const auto more = places == 0 ? FIRST_CAPACITY : places * 2;
	auto *larger = static_cast<thread_records::Record **>(realloc(items, more * sizeof(*items)));
	if (larger == nullptr) {
		return false;
	}
	for (auto i = places; i < more; ++i) {
		larger[i] = nullptr;
	}
	items = larger;
	places = more;
	return true;
}

} // namespace qos::pthread::thread_table::detail

namespace qos::pthread::thread_table {

namespace waiting = qos::posix::waiting;

bool add(posix::thread_records::Record &record)
{
	const waiting::Hold hold{detail::lock};
	for (std::uint32_t i = 0; i < detail::capacity; ++i) {
		if (detail::records[i] == nullptr) {
			detail::records[i] = &record;
			return true;
		}
	}
	const auto first_new = detail::capacity;
	if (!detail::grow(detail::records, detail::capacity)) {
		return false;
	}
	detail::records[first_new] = &record;
	return true;
}

void remove(posix::thread_records::Record &record)
{
	const waiting::Hold hold{detail::lock};
	for (std::uint32_t i = 0; i < detail::capacity; ++i) {
		if (detail::records[i] == &record) {
			detail::records[i] = nullptr;
		}
	}
}

void keep_only(posix::thread_records::Record &record)
{
	__atomic_store_n(&detail::lock, 0u, __ATOMIC_RELEASE);
	const waiting::Hold hold{detail::lock};
	for (std::uint32_t i = 0; i < detail::capacity; ++i) {
		if (detail::records[i] != &record) {
			detail::records[i] = nullptr;
		}
	}
}

bool is_known(const pthread_t thread)
{
	if (thread == reinterpret_cast<pthread_t>(&posix::thread_records::main_thread())) {
		return true;
	}
	const waiting::Hold hold{detail::lock};
	for (std::uint32_t i = 0; i < detail::capacity; ++i) {
		if (detail::records[i] != nullptr && reinterpret_cast<pthread_t>(detail::records[i]) == thread) {
			return true;
		}
	}
	return false;
}

void for_each(void (*const visit)(posix::thread_records::Record &record, void *argument), void *const argument)
{
	const waiting::Hold hold{detail::lock};
	for (std::uint32_t i = 0; i < detail::capacity; ++i) {
		if (detail::records[i] != nullptr) {
			visit(*detail::records[i], argument);
		}
	}
}

List::~List()
{
	free(items_);
}

bool List::push(posix::thread_records::Record &record)
{
	if (count_ == capacity_ && !detail::grow(items_, capacity_)) {
		return false;
	}
	items_[count_++] = &record;
	return true;
}

void List::pop()
{
	--count_;
}

std::uint32_t List::size() const
{
	return count_;
}

posix::thread_records::Record &List::operator[](const std::uint32_t index) const
{
	return *items_[index];
}

void List::clear()
{
	count_ = 0;
}

} // namespace qos::pthread::thread_table
