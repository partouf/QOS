// The time (<sys/time.h>, <time.h>) on QKernel's clocks (the runtime's
// qos/runtime/clock.h): gettimeofday, clock_gettime, clock_getres,
// nanosleep and times (under picolibc's clock()). picolibc's time() is
// built on gettimeofday.
#include <errno.h>
#include <sys/time.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#include "qos/abi/syscall.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/system_call.h"

#include <cstdint>

namespace qos::posix::time::detail {

constexpr std::int64_t NANOSECONDS_PER_SECOND = 1000000000;
constexpr std::int64_t NANOSECONDS_PER_MICROSECOND = 1000;
constexpr std::uint32_t MICROSECONDS_PER_SECOND = 1000000;
constexpr std::int64_t REST_MICROSECONDS_MAX = 100000;	// the longest rest QKernel gives in one

// Nanoseconds of the clock (the runtime's) into time; false if the kernel
// refuses
bool read_clock(const std::uint32_t clock, std::int64_t &time)
{
	const auto now = clock == qos::syscall::UTC_CLOCK ? qos::runtime::clock::utc() : qos::runtime::clock::monotonic();
	if (!now) {
		return false;
	}
	time = now->count();
	return true;
}

// The monotonic clock when the program started (its constructors run):
// times() counts from it. Only in programs that use the time.
std::int64_t start;

[[gnu::constructor]] void note_start()
{
	read_clock(qos::syscall::MONOTONIC_CLOCK, start);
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

// Both clocks count nanoseconds (QKernel's, with the TSC; without one
// they step by the timer's 10 ms, which a program can't see from here)
int clock_getres(const clockid_t clock, struct timespec *resolution)
{
	if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC) {
		errno = EINVAL;
		return -1;
	}
	if (resolution != nullptr) {
		resolution->tv_sec = 0;
		resolution->tv_nsec = 1;
	}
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
// it waits on the monotonic clock, resting between reads (YIELD with a
// time: halted, or the other programs of a shared core run). Not interrupted:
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
		// rest until the next read (the system call YIELD with a time): halted,
		// or on a shared core the other programs run meanwhile
		const auto left_microseconds = (wait - (now - start)) / detail::NANOSECONDS_PER_MICROSECOND;
		qos::runtime::system_call(qos::syscall::YIELD, static_cast<std::uint32_t>(
			left_microseconds < detail::REST_MICROSECONDS_MAX ? (left_microseconds > 0 ? left_microseconds : 1)
			: detail::REST_MICROSECONDS_MAX));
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

// Setting the time: only the UTC clock (CLOCK_REALTIME), and only by the
// system's clearances and the daemons (the system call SET_CLOCK: EPERM for the
// others); a step, the RTC set too (if it can't take the time, the clock
// is still set)
int clock_settime(const clockid_t which, const struct timespec *time)
{
	namespace detail = qos::posix::time::detail;
	if (which != CLOCK_REALTIME || time == nullptr || time->tv_sec < 0 || time->tv_nsec < 0
		|| time->tv_nsec >= detail::NANOSECONDS_PER_SECOND) {
		errno = EINVAL;
		return -1;
	}
	const std::int64_t nanoseconds = time->tv_sec * detail::NANOSECONDS_PER_SECOND + time->tv_nsec;
	const auto result = qos::runtime::system_call(qos::syscall::SET_CLOCK, reinterpret_cast<std::uintptr_t>(&nanoseconds));
	if (result == qos::syscall::NOT_ALLOWED) {
		errno = EPERM;
		return -1;
	}
	if (result == qos::syscall::ERROR) {
		errno = EINVAL;
		return -1;
	}
	return 0;
}

// The time zone is ignored (POSIX: its use is unspecified; QOS keeps UTC)
int settimeofday(const struct timeval *time, const struct timezone *)
{
	if (time == nullptr || time->tv_usec < 0 || time->tv_usec >= 1000000) {
		errno = EINVAL;
		return -1;
	}
	const struct timespec as_timespec{time->tv_sec, static_cast<long>(time->tv_usec) * 1000};
	return clock_settime(CLOCK_REALTIME, &as_timespec);
}

// Interval timers: QOS delivers no timer signals (SIGALRM, SIGVTALRM,
// SIGPROF), so none can be set; asked, every timer is off
int getitimer(const int which, struct itimerval *value)
{
	if (which != ITIMER_REAL && which != ITIMER_VIRTUAL && which != ITIMER_PROF) {
		errno = EINVAL;
		return -1;
	}
	*value = {};
	return 0;
}

int setitimer(const int which, const struct itimerval *__restrict value, struct itimerval *__restrict old)
{
	if (old != nullptr && getitimer(which, old) != 0) {
		return -1;
	}
	if (value != nullptr && (value->it_value.tv_sec != 0 || value->it_value.tv_usec != 0)) {
		errno = ENOSYS;	// no timer signals: it would never fire
		return -1;
	}
	return 0;
}

// nanosleep in microseconds (POSIX.1-2001; gone from POSIX 2008, but
// older code still uses it)
int usleep(const useconds_t microseconds)
{
	namespace detail = qos::posix::time::detail;
	const struct timespec duration{static_cast<time_t>(microseconds / detail::MICROSECONDS_PER_SECOND),
		static_cast<long>(microseconds % detail::MICROSECONDS_PER_SECOND * detail::NANOSECONDS_PER_MICROSECOND)};
	return nanosleep(&duration, nullptr);
}

// The time since the program started, in clock ticks (CLOCKS_PER_SEC, as
// clock() wants them): all of it user time, since a program has its
// processor to itself
clock_t times(struct tms *used)
{
	namespace detail = qos::posix::time::detail;
	std::int64_t now;
	if (!detail::read_clock(qos::syscall::MONOTONIC_CLOCK, now)) {
		errno = EIO;
		return static_cast<clock_t>(-1);
	}
	const auto ticks = static_cast<clock_t>((now - detail::start) / (detail::NANOSECONDS_PER_SECOND / CLOCKS_PER_SEC));
	if (used != nullptr) {
		used->tms_utime = ticks;
		used->tms_stime = 0;
		used->tms_cutime = 0;
		used->tms_cstime = 0;
	}
	return ticks;
}
