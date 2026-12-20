// Waiting between a program's threads (see waiting.h)
#include "threads/waiting.h"

#include "qos/modules/threads.h"

#include <atomic>
#include <cstdint>

namespace qos::posix::waiting {

namespace detail {

constexpr std::uint32_t FREE = 0;
constexpr std::uint32_t HELD = 1;
constexpr std::uint32_t CONTENDED = 2;

std::atomic_ref<std::uint32_t> atomic(std::uint32_t &word)
{
	return std::atomic_ref<std::uint32_t>{word};
}

} // namespace detail

Result wait_while(const std::uint32_t &word, const std::uint32_t expected, const std::uint32_t microseconds)
{
	const auto result = static_cast<::threads::WaitResult>(
		::threads::wait_while(reinterpret_cast<std::uintptr_t>(&word), expected, microseconds));
	switch (result) {
	case ::threads::WaitResult::CHANGED:
		return Result::CHANGED;
	case ::threads::WaitResult::TIMED_OUT:
		return Result::TIMED_OUT;
	default:	// FAILED only for a bad word or with every slot taken: look again
		return Result::WOKEN;
	}
}

void wake(const std::uint32_t &word, const std::uint32_t count)
{
	::threads::wake_waiting(reinterpret_cast<std::uintptr_t>(&word), count);
}

void lock(std::uint32_t &state)
{
	auto word = detail::atomic(state);
	auto seen = detail::FREE;
	if (word.compare_exchange_strong(seen, detail::HELD, std::memory_order_acquire)) {
		return;
	}
	// from here on it is marked CONTENDED, so the unlock wakes someone
	if (seen != detail::CONTENDED) {
		seen = word.exchange(detail::CONTENDED, std::memory_order_acquire);
	}
	while (seen != detail::FREE) {
		wait_while(state, detail::CONTENDED);
		seen = word.exchange(detail::CONTENDED, std::memory_order_acquire);
	}
}

bool try_lock(std::uint32_t &state)
{
	auto seen = detail::FREE;
	return detail::atomic(state).compare_exchange_strong(seen, detail::HELD, std::memory_order_acquire);
}

bool unlock(std::uint32_t &state)
{
	auto word = detail::atomic(state);
	const auto before = word.exchange(detail::FREE, std::memory_order_release);
	if (before == detail::CONTENDED) {
		wake(state, 1);
	}
	return before != detail::FREE;
}

Hold::Hold(std::uint32_t &state) : state_{state}
{
	lock(state_);
}

Hold::~Hold()
{
	unlock(state_);
}

} // namespace qos::posix::waiting
