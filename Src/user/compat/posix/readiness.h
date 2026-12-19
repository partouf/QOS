#pragma once
// poll's two halves (readiness.cpp), for a caller that must let go of its
// own lock while it waits (bin/linux): what is ready now and what to wait
// on use libposix's tables; the wait itself uses none of them.
#include "qos/modules/netsockets.h"

#include <poll.h>

#include <cstdint>
#include <vector>

namespace qos::posix::readiness {

// The descriptors ready now (revents set): how many
int ready_now(pollfd *fds, nfds_t count);

// What poll waits on until one of fds may be ready
struct Targets {
	std::vector<::sockets::WaitFor> sockets;	// netsockets': woken when one changes
	std::vector<::sockets::WaitFor> local;		// fs's local sockets: likewise
	bool has_others = false;	// others (a console, a pipe) are only asked again, after a rest
};
Targets targets_of(const pollfd *fds, nfds_t count);

// One wait, after nothing was ready: until a socket of targets changes, or
// a rest's length while others must be asked again (the longer, the longer
// it waited already: waited_ms), at most left_ms (a negative one: no limit).
// Network and local sockets together: the wait is netsockets', the local
// ones are asked again after the rest.
void wait_once(Targets &targets, std::int64_t waited_ms, std::int64_t left_ms);

} // namespace qos::posix::readiness
