// Waiting for descriptors: pselect6, poll, ppoll, epoll_wait; and futex
#pragma once

#include "process.h"

#include <cstdint>
#include <poll.h>

namespace linux_layer::waiting {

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
