// epoll (<sys/epoll.h>): a kind of descriptor holding the descriptors it
// watches; epoll_wait is poll over them (readiness.cpp), with what Linux's
// flags add: the data given back, EPOLLONESHOT and (as far as poll can
// tell) EPOLLET
#include <sys/epoll.h>

#include "events/epoll.h"
#include "descriptors.h"
#include "readiness.h"

#include <errno.h>
#include <poll.h>
#include <sys/stat.h>
#include <time.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace qos::posix::epoll::detail {

namespace descriptors = qos::posix::descriptors;

// The flags of epoll_ctl's events that aren't poll's
constexpr std::uint32_t BEHAVIOUR = EPOLLEXCLUSIVE | EPOLLWAKEUP | EPOLLONESHOT | EPOLLET;

struct Interest {
	int fd;
	descriptors::OpenFile file;	// what fd led to when added: it goes with it
	std::uint32_t events;
	epoll_data_t data;
	bool is_off;		// EPOLLONESHOT, reported: until EPOLL_CTL_MOD
	bool was_reported;	// EPOLLET, reported: left out while still ready, until used
	std::uint32_t uses_then;	// its file's uses when reported (descriptors::uses_of)
};

// The descriptors each epoll open file watches
constinit std::vector<Interest> watched[descriptors::DESCRIPTOR_COUNT] = {};

int epoll_close(const descriptors::OpenFile file)
{
	watched[descriptors::index_of(file)].clear();
	return 0;
}

int epoll_status(descriptors::OpenFile, struct stat *status)
{
	memset(status, 0, sizeof(*status));
	status->st_mode = S_IRUSR | S_IWUSR;	// no file type: Linux's anonymous inode
	return 0;
}

short epoll_readiness(descriptors::OpenFile file, short events);

constinit const descriptors::Operations OPERATIONS{
	.read = [](descriptors::OpenFile, std::span<char>) -> ssize_t { return descriptors::failed(EINVAL); },
	.write = [](descriptors::OpenFile, std::span<const char>) -> ssize_t { return descriptors::failed(EINVAL); },
	.close = epoll_close,
	.seek = nullptr,
	.status = epoll_status,
	.access_mode = [](descriptors::OpenFile) { return O_RDWR; },
	.readiness = epoll_readiness,
	.is_terminal = nullptr,
	.wait_on = nullptr,	// what it watches: poll asks again after a rest
};

// epfd's list, nullptr if epfd isn't an epoll descriptor (error: why)
std::vector<Interest> *list_of(const int epfd, int &error)
{
	const auto file = descriptors::open_file_of(epfd);
	if (file == descriptors::OpenFile::NONE) {
		error = EBADF;
		return nullptr;
	}
	if (descriptors::operations_of(file) != &OPERATIONS) {
		error = EINVAL;
		return nullptr;
	}
	return &watched[descriptors::index_of(file)];
}

// Whether fd is ready for events now (poll's view)
bool is_ready(const int fd, const std::uint32_t events)
{
	pollfd entry{.fd = fd, .events = static_cast<short>(events & ~BEHAVIOUR), .revents = 0};
	return qos::posix::readiness::ready_now(&entry, 1) != 0;
}

void fill(std::vector<Interest> &list, std::vector<pollfd> &fds, std::vector<Watch> &watches)
{
	std::erase_if(list, [](const Interest &interest) { return descriptors::open_file_of(interest.fd) != interest.file; });
	for (auto &interest : list) {
		if (interest.is_off) {
			continue;
		}
		if (interest.was_reported) {
			// EPOLLET: a new edge once the program read or wrote it since
			// (it took what was there), or it was seen not ready
			if (descriptors::uses_of(interest.file) == interest.uses_then && is_ready(interest.fd, interest.events)) {
				continue;
			}
			interest.was_reported = false;
		}
		fds.push_back({.fd = interest.fd, .events = static_cast<short>(interest.events & ~BEHAVIOUR), .revents = 0});
		watches.push_back({interest.fd, interest.events, interest.data});
	}
}

short epoll_readiness(const descriptors::OpenFile file, const short events)
{
	std::vector<pollfd> fds;
	std::vector<Watch> watches;
	fill(watched[descriptors::index_of(file)], fds, watches);
	return (events & POLLIN) != 0 && qos::posix::readiness::ready_now(fds.data(), fds.size()) != 0 ? POLLIN : 0;
}

} // namespace qos::posix::epoll::detail

namespace qos::posix::epoll {

int prepare(const int epfd, std::vector<pollfd> &fds, std::vector<Watch> &watches)
{
	int error = 0;
	auto *list = detail::list_of(epfd, error);
	if (list == nullptr) {
		return error;
	}
	fds.clear();
	watches.clear();
	detail::fill(*list, fds, watches);
	return 0;
}

int report(const int epfd, const std::vector<pollfd> &fds, const std::vector<Watch> &watches, epoll_event *const events,
	const int most)
{
	int error = 0;
	auto *list = detail::list_of(epfd, error);
	int count = 0;
	for (std::size_t i = 0; i < fds.size() && count < most; ++i) {
		if (fds[i].revents == 0 || (fds[i].revents & POLLNVAL) != 0) {
			continue;
		}
		events[count++] = {.events = static_cast<std::uint32_t>(static_cast<unsigned short>(fds[i].revents)),
			.data = watches[i].data};
		if (list == nullptr) {
			continue;
		}
		const auto interest = std::ranges::find(*list, watches[i].fd, &detail::Interest::fd);
		if (interest != list->end()) {
			interest->is_off = (interest->events & EPOLLONESHOT) != 0;
			interest->was_reported = (interest->events & EPOLLET) != 0;
			interest->uses_then = descriptors::uses_of(interest->file);
		}
	}
	return count;
}

} // namespace qos::posix::epoll

int epoll_create1(const int flags)
{
	namespace detail = qos::posix::epoll::detail;
	namespace descriptors = qos::posix::descriptors;
	if ((flags & ~EPOLL_CLOEXEC) != 0) {
		return descriptors::failed(EINVAL);
	}
	const int fd = descriptors::allocate(detail::OPERATIONS);	// (no exec here: EPOLL_CLOEXEC changes nothing)
	if (fd >= 0) {
		detail::watched[descriptors::index_of(descriptors::open_file_of(fd))].clear();
	}
	return fd;
}

int epoll_create(const int size)
{
	return size > 0 ? epoll_create1(0) : qos::posix::descriptors::failed(EINVAL);
}

int epoll_ctl(const int epfd, const int op, const int fd, struct epoll_event *const event)
{
	namespace detail = qos::posix::epoll::detail;
	namespace descriptors = qos::posix::descriptors;
	int error = 0;
	auto *list = detail::list_of(epfd, error);
	if (list == nullptr) {
		return descriptors::failed(error);
	}
	const auto file = descriptors::open_file_of(fd);
	if (file == descriptors::OpenFile::NONE) {
		return descriptors::failed(EBADF);
	}
	if (fd == epfd) {
		return descriptors::failed(EINVAL);
	}
	const auto interest = std::ranges::find(*list, fd, &detail::Interest::fd);
	switch (op) {
	case EPOLL_CTL_ADD:
		if (event == nullptr) {
			return descriptors::failed(EFAULT);
		}
		if (interest != list->end()) {
			return descriptors::failed(EEXIST);
		}
		list->push_back({fd, file, event->events, event->data, false, false, 0});
		return 0;
	case EPOLL_CTL_MOD:
		if (event == nullptr) {
			return descriptors::failed(EFAULT);
		}
		if (interest == list->end()) {
			return descriptors::failed(ENOENT);
		}
		*interest = {fd, file, event->events, event->data, false, false, 0};
		return 0;
	case EPOLL_CTL_DEL:
		if (interest == list->end()) {
			return descriptors::failed(ENOENT);
		}
		list->erase(interest);
		return 0;
	default:
		return descriptors::failed(EINVAL);
	}
}

int epoll_wait(const int epfd, struct epoll_event *const events, const int maxevents, const int timeout)
{
	namespace epoll = qos::posix::epoll;
	namespace descriptors = qos::posix::descriptors;
	if (maxevents <= 0) {
		return descriptors::failed(EINVAL);
	}
	std::vector<pollfd> fds;
	std::vector<epoll::Watch> watches;
	if (const int error = epoll::prepare(epfd, fds, watches); error != 0) {
		return descriptors::failed(error);
	}
	if (poll(fds.data(), fds.size(), timeout) <= 0) {
		return 0;	// the time is up (or nothing to watch)
	}
	return epoll::report(epfd, fds, watches, events, maxevents);
}

int epoll_pwait(const int epfd, struct epoll_event *const events, const int maxevents, const int timeout, const sigset_t *)
{
	return epoll_wait(epfd, events, maxevents, timeout);
}

int epoll_pwait2(const int epfd, struct epoll_event *const events, const int maxevents, const struct timespec *const timeout,
	const sigset_t *)
{
	const int milliseconds = timeout == nullptr ? -1
		: static_cast<int>(timeout->tv_sec * 1000 + (timeout->tv_nsec + 999999) / 1000000);
	return epoll_wait(epfd, events, maxevents, milliseconds);
}
