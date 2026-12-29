// A lock to read together or change alone (shared_lock.h)
#include "shared_lock.h"

#include <atomic>
#include <cstdint>

namespace fs {

SharedLock::Reading::Reading(SharedLock &lock) : lock_{lock}
{
	for (;;) {
		while ((lock_.state_.load(std::memory_order_relaxed) & CHANGING) != 0) {
			__builtin_ia32_pause();
		}
		if ((lock_.state_.fetch_add(1, std::memory_order_acquire) & CHANGING) == 0) {
			return;
		}
		lock_.state_.fetch_sub(1, std::memory_order_relaxed);
	}
}

SharedLock::Reading::~Reading()
{
	lock_.state_.fetch_sub(1, std::memory_order_release);
}

void SharedLock::lock()
{
	state_.fetch_or(CHANGING, std::memory_order_acquire);
	while (state_.load(std::memory_order_acquire) != CHANGING) {
		__builtin_ia32_pause();
	}
}

bool SharedLock::try_lock()
{
	std::uint32_t expected = 0;
	return state_.compare_exchange_strong(expected, CHANGING, std::memory_order_acquire);
}

void SharedLock::unlock()
{
	state_.fetch_and(~CHANGING, std::memory_order_release);
}

} // namespace fs
