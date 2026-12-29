#pragma once
// A lock many may hold at once to read, or one to change (shared_lock.cpp).
// Not re-entrant, waits in a loop. One changer at a time is the caller's to
// see to, with a lock of its own. Never taken in an interrupt handler.
#include <atomic>
#include <cstdint>

namespace fs {

class SharedLock {
public:
	constexpr SharedLock() = default;
	SharedLock(const SharedLock &) = delete;
	SharedLock &operator=(const SharedLock &) = delete;

	class Reading {
	public:
		explicit Reading(SharedLock &lock);
		~Reading();
		Reading(const Reading &) = delete;
		Reading &operator=(const Reading &) = delete;

	private:
		SharedLock &lock_;
	};

	void lock();		// new readers wait from here on, for those there are it waits
	bool try_lock();	// whether nobody was reading
	void unlock();

private:
	static constexpr std::uint32_t CHANGING = 1u << 31;

	std::atomic<std::uint32_t> state_{0};	// how many read, and CHANGING
};

} // namespace fs
