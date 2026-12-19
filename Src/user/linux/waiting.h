// Waiting for descriptors: pselect6, poll, ppoll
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

} // namespace linux_layer::waiting
