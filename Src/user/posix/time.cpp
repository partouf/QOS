// The time (<sys/time.h>, <time.h>) on QKernel's clocks (the system call
// CLOCK, qos/kernel/clock.h): gettimeofday, clock_gettime, nanosleep. picolibc's
// time() is built on gettimeofday.
#include <errno.h>
#include <sys/time.h>
#include <time.h>

#include "qos/abi/syscall.h"
#include "qos/runtime/system_call.h"

#include <cstdint>

namespace qos::posix::time::detail {

constexpr std::int64_t NANOSECONDS_PER_SECOND = 1000000000;

// Nanoseconds of the clock into time; false if the kernel refuses
bool read_clock(const std::uint32_t clock, std::int64_t &time)
{
	return qos::runtime::system_call(qos::syscall::CLOCK, clock, reinterpret_cast<std::uintptr_t>(&time))
		== 0;
}

} // namespace qos::posix::time::detail

int gettimeofday(struct timeval *now, void *)
{
	namespace detail = qos::posix::time::detail;
	if (now == nullptr) {
		return 0;
	}
	std::int64_t time;
	if (!detail::read_clock(qos::syscall::UTC_CLOCK, time)) {
		errno = EIO;
		return -1;
	}
	now->tv_sec = time / detail::NANOSECONDS_PER_SECOND;
	now->tv_usec = static_cast<suseconds_t>(time % detail::NANOSECONDS_PER_SECOND / 1000);
	return 0;
}

// CLOCK_REALTIME is UTC; CLOCK_MONOTONIC counts from QKernel's start
int clock_gettime(const clockid_t clock, struct timespec *now)
{
	namespace detail = qos::posix::time::detail;
	std::uint32_t which;
	switch (clock) {
	case CLOCK_REALTIME:
		which = qos::syscall::UTC_CLOCK;
		break;
	case CLOCK_MONOTONIC:
		which = qos::syscall::MONOTONIC_CLOCK;
		break;
	default:
		errno = EINVAL;
		return -1;
	}
	std::int64_t time;
	if (now == nullptr || !detail::read_clock(which, time)) {
		errno = now == nullptr ? EFAULT : EIO;
		return -1;
	}
	now->tv_sec = time / detail::NANOSECONDS_PER_SECOND;
	now->tv_nsec = static_cast<long>(time % detail::NANOSECONDS_PER_SECOND);
	return 0;
}

// No sleeping system call yet: a program has its processor to itself, so
// it waits on the monotonic clock (pause between reads). Not interrupted:
// remaining is always 0.
int nanosleep(const struct timespec *duration, struct timespec *remaining)
{
	namespace detail = qos::posix::time::detail;
	if (duration == nullptr || duration->tv_sec < 0 || duration->tv_nsec < 0
		|| duration->tv_nsec >= detail::NANOSECONDS_PER_SECOND) {
		errno = EINVAL;
		return -1;
	}
	const std::int64_t wait = duration->tv_sec * detail::NANOSECONDS_PER_SECOND + duration->tv_nsec;
	std::int64_t start;
	if (!detail::read_clock(qos::syscall::MONOTONIC_CLOCK, start)) {
		errno = EIO;
		return -1;
	}
	for (std::int64_t now = start; now - start < wait;) {
		asm volatile("pause");
		if (!detail::read_clock(qos::syscall::MONOTONIC_CLOCK, now)) {
			errno = EIO;
			return -1;
		}
	}
	if (remaining != nullptr) {
		remaining->tv_sec = 0;
		remaining->tv_nsec = 0;
	}
	return 0;
}
