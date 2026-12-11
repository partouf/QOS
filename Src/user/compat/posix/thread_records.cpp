// What libposix keeps per thread (see thread_records.h)
#include "thread_records.h"

#include "waiting.h"

#include <atomic>
#include <cstdint>

namespace qos::posix::thread_records {

namespace detail {

// A thread's stack range and record: written with high last (release) and
// cleared with high first, so a reader that loads high (acquire) and then
// low and the record never matches a half-written entry; a reader only
// ever needs its own entry, written before its thread started
struct Range {
	std::uintptr_t low;
	std::uintptr_t high;	// 0: unused
	Record *record;
};

constinit Range ranges[MAX_RECORDS] = {};
constinit std::uint32_t table_lock = 0;	// for add, remove and for_each (current() takes none)
constinit Record main_record = {};

std::atomic_ref<std::uintptr_t> atomic(std::uintptr_t &word)
{
	return std::atomic_ref<std::uintptr_t>{word};
}

std::uintptr_t stack_pointer()
{
	std::uintptr_t esp;
	asm volatile("mov %0, esp" : "=r"(esp));
	return esp;
}

} // namespace detail

Record &current()
{
	const auto esp = detail::stack_pointer();
	for (auto &range : detail::ranges) {
		const auto high = detail::atomic(range.high).load(std::memory_order_acquire);
		if (high != 0 && esp < high && esp >= range.low) {
			return *range.record;
		}
	}
	return detail::main_record;
}

Record &main_thread()
{
	return detail::main_record;
}

bool add(Record &record)
{
	const waiting::Hold hold{detail::table_lock};
	for (auto &range : detail::ranges) {
		if (detail::atomic(range.high).load(std::memory_order_relaxed) == 0) {
			range.low = record.stack_low;
			range.record = &record;
			detail::atomic(range.high).store(record.stack_high, std::memory_order_release);
			return true;
		}
	}
	return false;
}

void remove(Record &record)
{
	const waiting::Hold hold{detail::table_lock};
	for (auto &range : detail::ranges) {
		if (range.record == &record) {
			detail::atomic(range.high).store(0, std::memory_order_release);
			range.record = nullptr;
		}
	}
}

bool is_known(const pthread_t thread)
{
	if (thread == reinterpret_cast<pthread_t>(&detail::main_record)) {
		return true;
	}
	const waiting::Hold hold{detail::table_lock};
	for (auto &range : detail::ranges) {
		if (range.high != 0 && reinterpret_cast<pthread_t>(range.record) == thread) {
			return true;
		}
	}
	return false;
}

void for_each(void (*const visit)(Record &record, void *argument), void *const argument)
{
	const waiting::Hold hold{detail::table_lock};
	for (auto &range : detail::ranges) {
		if (range.high != 0) {
			visit(*range.record, argument);
		}
	}
}

} // namespace qos::posix::thread_records
