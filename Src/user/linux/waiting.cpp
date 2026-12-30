// Waiting for descriptors (waiting.h), with libposix's select
#include "waiting.h"
#include "children.h"
#include "threads.h"
#include "translation.h"

#include "../compat/posix/events/epoll.h"
#include "../compat/posix/readiness.h"
#include "../compat/posix/threads/waiting.h"

#include <algorithm>
#include <cerrno>
#include <ctime>
#include <fcntl.h>
#include <sys/select.h>
#include <vector>

namespace linux_layer::waiting::detail {

constexpr std::uint32_t WORD_BITS = 32;

bool has(const Descriptors &set, const std::int32_t descriptor)
{
	return (set.bits[descriptor / WORD_BITS] >> descriptor % WORD_BITS & 1) != 0;
}

std::int64_t now_ms()
{
	timespec time{};
	clock_gettime(CLOCK_MONOTONIC, &time);
	return std::int64_t{time.tv_sec} * 1000 + time.tv_nsec / 1000000;
}

// poll with the lock around the system calls held for libposix's tables
// and let go only while it waits (readiness.h): milliseconds below 0, for
// good. -EINTR when a copy's end brings a SIGCHLD (children::note_ended)
std::int32_t poll_locked(pollfd *const descriptors, const std::uint32_t count, const std::int32_t milliseconds)
{
	namespace readiness = qos::posix::readiness;
	const auto start = now_ms();
	for (;;) {
		const auto ready = readiness::ready_now(descriptors, count);
		const auto waited = now_ms() - start;
		if (ready != 0 || milliseconds == 0 || (milliseconds > 0 && waited >= milliseconds)) {
			return ready;
		}
		static_cast<void>(children::note_ended());
		if (threads::has_deliverable()) {
			return -EINTR;	// a handler to run (the end of the call does)
		}
		std::int64_t left = milliseconds < 0 ? -1 : milliseconds - waited;
		if (children::has_running()) {
			left = left < 0 ? children::LOOK_MILLISECONDS : std::min<std::int64_t>(left, children::LOOK_MILLISECONDS);
		}
		if (const auto timer = threads::until_next_timer(); timer >= 0) {	// has_deliverable then looks at it
			const auto milliseconds_left = (timer + 999999) / 1000000;
			left = left < 0 ? milliseconds_left : std::min(left, milliseconds_left);
		}
		auto targets = readiness::targets_of(descriptors, count);
		const threads::Unlocked unlocked;
		readiness::wait_once(targets, waited, left);
	}
}

} // namespace linux_layer::waiting::detail

namespace linux_layer::waiting {

Attempt::Attempt(const int descriptor, const bool is_nonblocking_call)
	: descriptor_(descriptor), flags_(fcntl(descriptor, F_GETFL)), start_ms_(detail::now_ms())
{
	may_wait_ = flags_ >= 0 && (flags_ & O_NONBLOCK) == 0 && !is_nonblocking_call;
}

void Attempt::begin() const
{
	if (may_wait_) {
		fcntl(descriptor_, F_SETFL, flags_ | O_NONBLOCK);
	}
}

bool Attempt::is_done(const std::intptr_t returned) const
{
	const int error = errno;
	if (may_wait_) {
		fcntl(descriptor_, F_SETFL, flags_);
	}
	errno = error;
	return returned >= 0 || error != EAGAIN || !may_wait_;
}

bool Attempt::wait(const short events, const std::int64_t timeout_ms) const
{
	namespace readiness = qos::posix::readiness;
	const auto waited = detail::now_ms() - start_ms_;
	if (timeout_ms > 0 && waited >= timeout_ms) {
		errno = EAGAIN;	// as Linux says it
		return false;
	}
	const pollfd asked{.fd = descriptor_, .events = events, .revents = 0};
	auto targets = readiness::targets_of(&asked, 1);
	const threads::Unlocked unlocked;	// libposix isn't touched while it waits
	readiness::wait_once(targets, waited, timeout_ms > 0 ? timeout_ms - waited : -1);
	return true;
}

} // namespace linux_layer::waiting

namespace linux_layer::waiting {

template <typename Time>
std::int32_t select(const std::int32_t count, Descriptors *const reads, Descriptors *const writes, Descriptors *const exceptions,
	const Time *const timeout)
{
	constexpr std::int32_t MOST = 1024;
	if (count < 0 || count > MOST) {
		return -EINVAL;
	}
	constexpr std::int64_t LONGEST_MS = 0x7FFFFFFF;
	// as poll: readable is POLLIN (or an error or the end: a read wouldn't
	// wait either), writable POLLOUT (or an error); nothing is exceptional
	std::vector<pollfd> asked;
	for (std::int32_t descriptor = 0; descriptor < count; ++descriptor) {
		const bool is_read = reads != nullptr && detail::has(*reads, descriptor);
		const bool is_written = writes != nullptr && detail::has(*writes, descriptor);
		const bool is_exceptional = exceptions != nullptr && detail::has(*exceptions, descriptor);
		if (!is_read && !is_written && !is_exceptional) {
			continue;
		}
		if (fcntl(descriptor, F_GETFL) < 0) {
			return -translation::linux_error(EBADF);
		}
		asked.push_back({.fd = descriptor, .events = static_cast<short>((is_read ? POLLIN : 0) | (is_written ? POLLOUT : 0)),
			.revents = 0});
	}
	std::int32_t milliseconds = -1;
	if (timeout != nullptr) {
		if (timeout->seconds < 0 || timeout->nanoseconds < 0) {
			return -EINVAL;
		}
		const auto ms = std::int64_t{timeout->seconds} * 1000 + (std::int64_t{timeout->nanoseconds} + 999999) / 1000000;
		milliseconds = static_cast<std::int32_t>(std::min(ms, LONGEST_MS));
	}
	if (detail::poll_locked(asked.data(), static_cast<std::uint32_t>(asked.size()), milliseconds) == -EINTR) {
		return -EINTR;
	}
	for (auto *set : {reads, writes, exceptions}) {
		if (set != nullptr) {
			*set = Descriptors{};
		}
	}
	std::int32_t ready = 0;
	for (const auto &entry : asked) {
		const auto bit = 1u << entry.fd % detail::WORD_BITS;
		const bool is_readable = reads != nullptr && (entry.events & POLLIN) != 0
			&& (entry.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) != 0;
		const bool is_writable = writes != nullptr && (entry.events & POLLOUT) != 0
			&& (entry.revents & (POLLOUT | POLLERR | POLLNVAL)) != 0;
		if (is_readable) {
			reads->bits[entry.fd / detail::WORD_BITS] |= bit;
			++ready;
		}
		if (is_writable) {
			writes->bits[entry.fd / detail::WORD_BITS] |= bit;
			++ready;
		}
	}
	return ready;
}

std::int32_t poll(pollfd *const descriptors, const std::uint32_t count, const std::int32_t milliseconds)
{
	if (descriptors == nullptr && count != 0) {
		return -translation::linux_error(EFAULT);
	}
	return detail::poll_locked(descriptors, count, milliseconds);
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

std::int32_t epoll_wait(const std::int32_t epoll, void *const events, const std::int32_t most, const std::int32_t milliseconds)
{
	namespace epolls = qos::posix::epoll;
	if (most <= 0) {
		return -EINVAL;
	}
	std::vector<pollfd> descriptors;
	std::vector<epolls::Watch> watches;
	if (const int error = epolls::prepare(epoll, descriptors, watches); error != 0) {
		return -translation::linux_error(error);
	}
	const auto ready = detail::poll_locked(descriptors.data(), static_cast<std::uint32_t>(descriptors.size()), milliseconds);
	if (ready <= 0) {
		return ready;	// the time is up (0), or -EINTR
	}
	return epolls::report(epoll, descriptors, watches, static_cast<epoll_event *>(events), most);
}

std::int32_t epoll_wait(const std::int32_t epoll, void *const events, const std::int32_t most, const process::Time64 *const timeout)
{
	constexpr std::int64_t MOST = 0x7FFFFFFF;
	if (timeout == nullptr) {
		return waiting::epoll_wait(epoll, events, most, -1);
	}
	if (timeout->seconds < 0 || timeout->nanoseconds < 0) {
		return -EINVAL;
	}
	const auto milliseconds = std::int64_t{timeout->seconds} * 1000 + (std::int64_t{timeout->nanoseconds} + 999999) / 1000000;
	return waiting::epoll_wait(epoll, events, most, static_cast<std::int32_t>(std::min(milliseconds, MOST)));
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
