#pragma once
// Waiting between a program's threads (libposix): on a 32-bit word, through
// QKernel's module threads (wait_while, wake_waiting), and a lock built on
// it. Every lock in libposix and the C library's (libc_locks.cpp) is one.
#include <cstdint>

namespace qos::posix::waiting {

enum class Result {
	WOKEN,		// woken (or spuriously): look at the word again
	CHANGED,	// it didn't hold expected
	TIMED_OUT,
};

// Wait while word holds expected, at most microseconds (0: no limit)
Result wait_while(const std::uint32_t &word, std::uint32_t expected, std::uint32_t microseconds = 0);

// Wake up to count of those waiting on word (ALL: every one)
constexpr std::uint32_t ALL = 0xFFFFFFFF;
void wake(const std::uint32_t &word, std::uint32_t count);

// A lock on a word: 0 free, 1 held, 2 held and someone may wait (Drepper's
// "Futexes Are Tricky", mutex 2); the uncontended path is one atomic
// operation. Not recursive, no owner.
void lock(std::uint32_t &state);
bool try_lock(std::uint32_t &state);
// false if it wasn't held
bool unlock(std::uint32_t &state);

// The same held as a scope
class Hold {
public:
	explicit Hold(std::uint32_t &state);
	~Hold();
	Hold(const Hold &) = delete;
	Hold &operator=(const Hold &) = delete;

private:
	std::uint32_t &state_;
};

} // namespace qos::posix::waiting
