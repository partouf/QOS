#pragma once
// epoll's waiting in two halves (epoll.cpp), for a caller that must let go
// of its own lock while it waits (bin/linux), as readiness.h does for
// poll: what to poll for an epoll descriptor, and what to report of what
// poll found. The wait between them is poll's.
#include <poll.h>
#include <sys/epoll.h>

#include <cstdint>
#include <vector>

namespace qos::posix::epoll {

// A descriptor watched, as prepare found it (its entry may change or go
// while the caller waits: report goes by these)
struct Watch {
	int fd;
	std::uint32_t events;	// as epoll_ctl gave them
	epoll_data_t data;
};

// What to poll for epfd: one entry in fds per descriptor that may be
// reported now (not one EPOLLONESHOT reported already, not one EPOLLET
// reported that is still ready), its watch at the same index in watches.
// Watches of descriptors closed since are dropped. 0, or an errno
// (EBADF, EINVAL: not an epoll descriptor).
int prepare(int epfd, std::vector<pollfd> &fds, std::vector<Watch> &watches);

// What poll found in fds (revents) as events, at most most of them: how
// many. Those reported are noted (EPOLLONESHOT: off until EPOLL_CTL_MOD;
// EPOLLET: left out while still ready).
int report(int epfd, const std::vector<pollfd> &fds, const std::vector<Watch> &watches, epoll_event *events, int most);

} // namespace qos::posix::epoll
