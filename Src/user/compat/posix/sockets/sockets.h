#pragma once
// connect's parts (sockets.cpp), for a caller that lets go of its own lock
// while the handshake runs (bin/linux): begin and end use libposix's
// tables, netsockets::connect between them none.
#include "qos/modules/netsockets.h"

#include <sys/socket.h>

#include <expected>
#include <optional>

namespace qos::posix::sockets {

// Checks connect's arguments and does what needs no handshake: a datagram
// socket is connected (or disconnected) at once (nothing). For a stream:
// what to hand netsockets::connect. An errno if it fails.
std::expected<std::optional<netsockets::ConnectSetup>, int> begin_connect(int fd, const struct sockaddr *address,
	socklen_t length);

// The stream socket connected with info (or why not): 0 or an errno. A
// stream that came while fd was closed or connected meanwhile is aborted.
int end_connect(int fd, const std::expected<netsockets::StreamInfo, netsockets::StreamError> &info);

} // namespace qos::posix::sockets
