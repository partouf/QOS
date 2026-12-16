// Waiting for descriptors: pselect6
#pragma once

#include "process.h"

#include <cstdint>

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

} // namespace linux_layer::waiting
