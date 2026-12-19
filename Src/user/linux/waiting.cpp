// Waiting for descriptors (waiting.h), with libposix's select
#include "waiting.h"
#include "threads.h"
#include "translation.h"

#include "../compat/posix/waiting.h"

#include <algorithm>
#include <cerrno>
#include <ctime>
#include <sys/select.h>

namespace linux_layer::waiting::detail {

constexpr std::uint32_t WORD_BITS = 32;

bool has(const Descriptors &set, const std::int32_t descriptor)
{
	return (set.bits[descriptor / WORD_BITS] >> descriptor % WORD_BITS & 1) != 0;
}

// QOS's set has room for fewer descriptors: it has fewer
fd_set *to_own(const Descriptors *set, const std::int32_t count, fd_set &own)
{
	if (set == nullptr) {
		return nullptr;
	}
	FD_ZERO(&own);
	for (std::int32_t descriptor = 0; descriptor < count; ++descriptor) {
		if (has(*set, descriptor)) {
			FD_SET(descriptor, &own);
		}
	}
	return &own;
}

void from_own(const fd_set &own, const std::int32_t count, Descriptors *set)
{
	if (set == nullptr) {
		return;
	}
	for (std::int32_t descriptor = 0; descriptor < count; ++descriptor) {
		const auto bit = 1u << descriptor % WORD_BITS;
		auto &word = set->bits[descriptor / WORD_BITS];
		word = FD_ISSET(descriptor, &own) ? word | bit : word & ~bit;
	}
}

} // namespace linux_layer::waiting::detail

namespace linux_layer::waiting {

template <typename Time>
std::int32_t select(const std::int32_t count, Descriptors *const reads, Descriptors *const writes, Descriptors *const exceptions,
	const Time *const timeout)
{
	constexpr std::int32_t MOST = 1024;
	if (count < 0 || count > MOST) {
		return -EINVAL;
	}
	const auto used = std::min<std::int32_t>(count, FD_SETSIZE);
	fd_set own_reads;
	fd_set own_writes;
	fd_set own_exceptions;
	timeval time{};
	if (timeout != nullptr) {
		time.tv_sec = static_cast<time_t>(timeout->seconds);
		time.tv_usec = static_cast<suseconds_t>((timeout->nanoseconds + 999) / 1000);
	}
	const auto ready = ::select(used, detail::to_own(reads, used, own_reads), detail::to_own(writes, used, own_writes),
		detail::to_own(exceptions, used, own_exceptions), timeout != nullptr ? &time : nullptr);
	if (ready < 0) {
		return -translation::linux_error(errno);
	}
	detail::from_own(own_reads, used, reads);
	detail::from_own(own_writes, used, writes);
	detail::from_own(own_exceptions, used, exceptions);
	return ready;
}

std::int32_t poll(pollfd *const descriptors, const std::uint32_t count, const std::int32_t milliseconds)
{
	const auto ready = ::poll(descriptors, count, milliseconds < 0 ? -1 : milliseconds);
	return ready < 0 ? -translation::linux_error(errno) : ready;
}

template <typename Time>
std::int32_t poll(pollfd *const descriptors, const std::uint32_t count, const Time *const timeout)
{
	constexpr std::int64_t MOST = 0x7FFFFFFF;	// milliseconds poll takes
	if (timeout == nullptr) {
		return waiting::poll(descriptors, count, -1);
	}
	if (timeout->seconds < 0 || timeout->nanoseconds < 0) {
		return -EINVAL;
	}
	const auto milliseconds = std::int64_t{timeout->seconds} * 1000 + (std::int64_t{timeout->nanoseconds} + 999999) / 1000000;
	return waiting::poll(descriptors, count, static_cast<std::int32_t>(std::min(milliseconds, MOST)));
}

template <typename Time>
std::int32_t futex(const std::uint32_t *const word, const std::uint32_t operation, const std::uint32_t value,
	const Time *const timeout)
{
	constexpr std::uint32_t COMMAND = 0x7F;	// without FUTEX_PRIVATE_FLAG and FUTEX_CLOCK_REALTIME
	constexpr std::uint32_t REALTIME = 0x100;	// FUTEX_CLOCK_REALTIME
	constexpr std::uint32_t WAIT = 0, WAKE = 1, WAIT_BITSET = 9, WAKE_BITSET = 10;
	constexpr std::int64_t SECOND = 1000000000;
	constexpr std::int64_t LONGEST = 0xFFFFFFF0;	// microseconds wait_while takes
	switch (operation & COMMAND) {
	case WAKE:
	case WAKE_BITSET:
		qos::posix::waiting::wake(*word, value);
		return static_cast<std::int32_t>(std::min<std::uint32_t>(value, 0x7FFFFFFF));
	case WAIT:
	case WAIT_BITSET: {
		std::uint32_t microseconds = 0;	// no limit
		if (timeout != nullptr) {
			// FUTEX_WAIT's timeout is relative, FUTEX_WAIT_BITSET's an end on
			// the clock the flag names
			auto left = std::int64_t{timeout->seconds} * SECOND + timeout->nanoseconds;
			if ((operation & COMMAND) == WAIT_BITSET) {
				timespec now;
				clock_gettime((operation & REALTIME) != 0 ? CLOCK_REALTIME : CLOCK_MONOTONIC, &now);
				left -= std::int64_t{now.tv_sec} * SECOND + now.tv_nsec;
			}
			if (left <= 0) {
				return -translation::linux_error(ETIMEDOUT);
			}
			microseconds = static_cast<std::uint32_t>(std::clamp<std::int64_t>((left + 999) / 1000, 1, LONGEST));
		}
		const threads::Unlocked unlocked;
		switch (qos::posix::waiting::wait_while(*word, value, microseconds)) {
		case qos::posix::waiting::Result::CHANGED: return -translation::linux_error(EAGAIN);
		case qos::posix::waiting::Result::TIMED_OUT: return -translation::linux_error(ETIMEDOUT);
		case qos::posix::waiting::Result::WOKEN: return 0;
		}
		return 0;
	}
	default:
		return -translation::linux_error(ENOSYS);
	}
}

template std::int32_t futex(const std::uint32_t *, std::uint32_t, std::uint32_t, const process::Time32 *);
template std::int32_t futex(const std::uint32_t *, std::uint32_t, std::uint32_t, const process::Time64 *);

template std::int32_t poll(pollfd *, std::uint32_t, const process::Time32 *);
template std::int32_t poll(pollfd *, std::uint32_t, const process::Time64 *);

template std::int32_t select(std::int32_t, Descriptors *, Descriptors *, Descriptors *, const process::Time32 *);
template std::int32_t select(std::int32_t, Descriptors *, Descriptors *, Descriptors *, const process::Time64 *);

} // namespace linux_layer::waiting
