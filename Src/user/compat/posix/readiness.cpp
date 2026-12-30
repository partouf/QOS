// poll and select over the descriptor table: each kind says whether a
// descriptor is ready now, without waiting (descriptors::Operations::
// readiness); waiting is asking again until something is or the time is
// up. Between rounds it waits on the sockets among them (netsockets::wait,
// or fs::wait_sockets if all are local:
// woken when one changes, the core free meanwhile); while other kinds are
// among them too (a console, a pipe), which nothing wakes, at most a rest's
// length, and without sockets a rest (the system call YIELD with a time:
// the core naps, or on a shared core, Docs/Cooperative.md, the other
// programs run).
#include <errno.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/time.h>
#include <time.h>

#include "descriptors.h"
#include "readiness.h"
#include "qos/abi/syscall.h"
#include "qos/modules/fs.h"
#include "qos/runtime/system_call.h"

#include <array>
#include <cstdint>

namespace qos::posix::readiness::detail {

// Between rounds, the longer the longer it waits already (as netstack's own
// waits): microseconds
std::uint32_t rest_after(const std::int64_t waited_ms)
{
	return waited_ms < 20 ? 200 : waited_ms < 1000 ? 1000 : 5000;
}

std::int64_t now_ms()
{
	timespec time{};
	clock_gettime(CLOCK_MONOTONIC, &time);
	return static_cast<std::int64_t>(time.tv_sec) * 1000 + time.tv_nsec / 1000000;
}

} // namespace qos::posix::readiness::detail

namespace qos::posix::readiness {

int ready_now(pollfd *fds, const nfds_t count)
{
	namespace descriptors = qos::posix::descriptors;
	int ready = 0;
	for (nfds_t i = 0; i < count; ++i) {
		auto &entry = fds[i];
		entry.revents = 0;
		if (entry.fd < 0) {
			continue;
		}
		const auto file = descriptors::open_file_of(entry.fd);
		const auto *operations = descriptors::operations_of(file);
		entry.revents = operations == nullptr ? static_cast<short>(POLLNVAL)
						      : static_cast<short>(operations->readiness(file, entry.events)
							      & (entry.events | POLLERR | POLLHUP));
		if (entry.revents != 0) {
			++ready;
		}
	}
	return ready;
}

Targets targets_of(const pollfd *fds, const nfds_t count)
{
	namespace descriptors = qos::posix::descriptors;
	Targets targets;
	for (nfds_t i = 0; i < count; ++i) {
		if (fds[i].fd < 0) {
			continue;
		}
		const auto file = descriptors::open_file_of(fds[i].fd);
		const auto *operations = descriptors::operations_of(file);
		::sockets::WaitFor target{};
		const auto through = operations != nullptr && operations->wait_on != nullptr
			? operations->wait_on(file, fds[i].events, target) : descriptors::WaitThrough::NOTHING;
		if (through == descriptors::WaitThrough::NETSOCKETS) {
			targets.sockets.push_back(target);
		} else if (through == descriptors::WaitThrough::FS) {
			targets.local.push_back(target);
		} else {
			targets.has_others = true;
		}
	}
	return targets;
}

void wait_once(Targets &targets, const std::int64_t waited_ms, const std::int64_t left_ms)
{
	namespace detail = qos::posix::readiness::detail;
	constexpr std::int64_t LONGEST_MS = 0x7FFFFFFF;
	const auto rest = static_cast<std::int64_t>(detail::rest_after(waited_ms));	// microseconds
	if (targets.sockets.empty() && targets.local.empty()) {
		const auto microseconds = left_ms >= 0 && left_ms * 1000 < rest ? left_ms * 1000 : rest;
		qos::runtime::system_call(qos::syscall::YIELD, static_cast<std::uint32_t>(microseconds));
		return;
	}
	auto limit = left_ms < 0 || left_ms > LONGEST_MS ? LONGEST_MS : left_ms;
	if (targets.has_others) {
		const auto rest_ms = (rest + 999) / 1000;
		limit = limit < rest_ms ? limit : rest_ms;
	}
	const auto limit_ms = static_cast<std::uint32_t>(limit < 1 ? 1 : limit);
	if (targets.sockets.empty()) {
		static_cast<void>(fs::wait_sockets(targets.local, limit_ms));
		return;
	}
	auto things = targets.sockets;
	for (auto thing : targets.local) {
		thing.kind = thing.kind == ::sockets::Kind::LISTENER ? ::sockets::Kind::LOCAL_LISTENER : ::sockets::Kind::LOCAL_STREAM;
		things.push_back(thing);
	}
	static_cast<void>(netsockets::wait(things, limit_ms));
}

} // namespace qos::posix::readiness

int poll(struct pollfd fds[], const nfds_t count, const int timeout_ms)
{
	namespace detail = qos::posix::readiness::detail;
	namespace readiness = qos::posix::readiness;
	namespace descriptors = qos::posix::descriptors;
	if (fds == nullptr && count != 0) {
		return descriptors::failed(EFAULT);
	}
	const auto start = detail::now_ms();
	for (;;) {
		const int ready = readiness::ready_now(fds, count);
		const auto waited = detail::now_ms() - start;
		if (ready != 0 || timeout_ms == 0 || (timeout_ms > 0 && waited >= timeout_ms)) {
			return ready;
		}
		auto targets = readiness::targets_of(fds, count);
		readiness::wait_once(targets, waited, timeout_ms < 0 ? -1 : timeout_ms - waited);
	}
}

// poll over the sets: readable is POLLIN (or an error or the end: a read
// would then not wait either), writable POLLOUT (or an error); nothing is
// ever exceptional (no out-of-band data)
int select(const int count, fd_set *reads, fd_set *writes, fd_set *exceptions, struct timeval *timeout)
{
	namespace detail = qos::posix::readiness::detail;
	namespace descriptors = qos::posix::descriptors;
	if (count < 0 || count > FD_SETSIZE) {
		return descriptors::failed(EINVAL);
	}
	std::array<pollfd, FD_SETSIZE> fds{};
	nfds_t used = 0;
	for (int fd = 0; fd < count; ++fd) {
		const short events = static_cast<short>((reads != nullptr && FD_ISSET(fd, reads) ? POLLIN : 0)
			| (writes != nullptr && FD_ISSET(fd, writes) ? POLLOUT : 0));
		const bool is_exceptional = exceptions != nullptr && FD_ISSET(fd, exceptions);
		if (events == 0 && !is_exceptional) {
			continue;
		}
		if (descriptors::operations_of(fd) == nullptr) {
			return descriptors::failed(EBADF);
		}
		fds[used++] = {.fd = fd, .events = events, .revents = 0};
	}
	int timeout_ms = -1;
	if (timeout != nullptr) {
		if (timeout->tv_sec < 0 || timeout->tv_usec < 0) {
			return descriptors::failed(EINVAL);
		}
		const auto ms = static_cast<std::int64_t>(timeout->tv_sec) * 1000 + (timeout->tv_usec + 999) / 1000;
		timeout_ms = ms > 0x7FFFFFFF ? 0x7FFFFFFF : static_cast<int>(ms);
	}
	const int ready = poll(fds.data(), used, timeout_ms);
	if (reads != nullptr) {
		FD_ZERO(reads);
	}
	if (writes != nullptr) {
		FD_ZERO(writes);
	}
	if (exceptions != nullptr) {
		FD_ZERO(exceptions);
	}
	int bits = 0;
	for (nfds_t i = 0; ready > 0 && i < used; ++i) {
		const auto &entry = fds[i];
		if (reads != nullptr && (entry.events & POLLIN) != 0 && (entry.revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
			FD_SET(entry.fd, reads);
			++bits;
		}
		if (writes != nullptr && (entry.events & POLLOUT) != 0 && (entry.revents & (POLLOUT | POLLERR)) != 0) {
			FD_SET(entry.fd, writes);
			++bits;
		}
	}
	return bits;
}
