// A spinlock (see qos/kernel/spinlock.h)
#include "qos/kernel/spinlock.h"

#include <atomic>
#include <cstdint>

// Internal to this file
namespace qos::spinlock::detail {

constexpr std::uint32_t FREE = 0;
constexpr std::uint32_t TAKEN = 1;

} // namespace qos::spinlock::detail

using namespace qos::spinlock::detail;

namespace qos {

void SpinLock::lock()
{
	// While waiting, only read the word: an xchg on every round would keep
	// pulling it away from the holder
	std::atomic_ref<std::uint32_t> word{word_};
	while (word.exchange(TAKEN, std::memory_order_acquire) != FREE) {
		while (word.load(std::memory_order_relaxed) != FREE) {
			asm volatile("pause");
		}
	}
}

bool SpinLock::try_lock()
{
	return std::atomic_ref<std::uint32_t>{word_}.exchange(TAKEN, std::memory_order_acquire) == FREE;
}

void SpinLock::unlock()
{
	std::atomic_ref<std::uint32_t>{word_}.store(FREE, std::memory_order_release);
}

} // namespace qos
