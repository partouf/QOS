// Waiting for descriptors: pselect6, poll, ppoll, epoll_wait; and futex;
// and any call that may wait on one (read, write, send, ...) without the
// lock (threads.h) while it waits
#pragma once

#include "process.h"

#include <cstdint>
#include <poll.h>

namespace linux_layer::waiting {

// One try at a call that may wait on descriptor (Waiting below)
class Attempt {
public:
	// is_nonblocking_call: the call itself doesn't wait (MSG_DONTWAIT)
	Attempt(int descriptor, bool is_nonblocking_call);

	// Around the call: the descriptor non-blocking for its time, if it may wait
	void begin() const;
	// After it: whether returned (a size, or -1 with errno) is the answer,
	// rather than EAGAIN on a descriptor that should have waited
	bool is_done(std::intptr_t returned) const;
	// Until events on the descriptor, without the lock; false once
	// timeout_ms (0: for good) has passed since the first try (errno EAGAIN)
	bool wait(short events, std::int64_t timeout_ms) const;

private:
	int descriptor_;
	int flags_;	// F_GETFL's, -1: not open
	bool may_wait_;
	std::int64_t start_ms_;
};

// call() (a libposix call on descriptor: a size, or -1 with errno) as Linux
// does it, but never waiting under the lock: tried non-blocking, and while
// that says EAGAIN on a descriptor the program didn't make non-blocking,
// events waited for without the lock, then tried again. Else a thread
// waiting in a read of a pipe would keep the program's other threads out
// of every call, the one that writes to it included.
template <typename Call>
std::intptr_t unlocked_while_waiting(const int descriptor, const short events, const std::int64_t timeout_ms,
	const bool is_nonblocking_call, const Call &call)
{
	const Attempt attempt{descriptor, is_nonblocking_call};
	for (;;) {
		attempt.begin();
		const std::intptr_t returned = call();
		if (attempt.is_done(returned) || !attempt.wait(events, timeout_ms)) {
			return returned;
		}
	}
}

// Linux's fd_set: 1024 descriptors, a bit each
struct Descriptors {
	std::uint32_t bits[32];
};

// timeout nullptr: for good. The signal mask isn't looked at (no signal
// comes while it waits).
template <typename Time>
std::int32_t select(std::int32_t count, Descriptors *reads, Descriptors *writes, Descriptors *exceptions, const Time *timeout);

extern template std::int32_t select(std::int32_t, Descriptors *, Descriptors *, Descriptors *, const process::Time32 *);
extern template std::int32_t select(std::int32_t, Descriptors *, Descriptors *, Descriptors *, const process::Time64 *);

// poll: Linux's struct pollfd and its flags are those of QOS's C library;
// milliseconds below 0: for good
std::int32_t poll(pollfd *descriptors, std::uint32_t count, std::int32_t milliseconds);

// ppoll: timeout nullptr for good; the signal mask isn't looked at
template <typename Time>
std::int32_t poll(pollfd *descriptors, std::uint32_t count, const Time *timeout);

extern template std::int32_t poll(pollfd *, std::uint32_t, const process::Time32 *);
extern template std::int32_t poll(pollfd *, std::uint32_t, const process::Time64 *);

// epoll_wait and epoll_pwait (the signal mask isn't looked at), on
// libposix's epoll (Src/user/compat/posix/events/epoll.h): events is
// Linux's epoll_event, most at least 1; milliseconds below 0: for good
std::int32_t epoll_wait(std::int32_t epoll, void *events, std::int32_t most, std::int32_t milliseconds);

// epoll_pwait2: timeout nullptr for good
std::int32_t epoll_wait(std::int32_t epoll, void *events, std::int32_t most, const process::Time64 *timeout);

// futex: FUTEX_WAIT and FUTEX_WAIT_BITSET (the bits not looked at) through
// libposix's waits on a word (QKernel's module threads): EAGAIN if the word
// no longer holds value, ETIMEDOUT, or 0 when woken; FUTEX_WAKE and
// FUTEX_WAKE_BITSET wake up to value of those waiting (the number woken
// isn't known here: value is given back). Other operations ENOSYS. Waits
// without the lock around the system calls (threads.h).
template <typename Time>
std::int32_t futex(const std::uint32_t *word, std::uint32_t operation, std::uint32_t value, const Time *timeout);

extern template std::int32_t futex(const std::uint32_t *, std::uint32_t, std::uint32_t, const process::Time32 *);
extern template std::int32_t futex(const std::uint32_t *, std::uint32_t, std::uint32_t, const process::Time64 *);

} // namespace linux_layer::waiting
