#pragma once

// Socket addresses both ways: a sockaddr_in (as a program passes it) and a
// netsockets::Endpoint. Pure: the C headers and netsockets.h's types.
#include <netinet/in.h>
#include <sys/socket.h>

#include "qos/modules/netsockets.h"

#include <expected>

namespace qos::posix::socket_addresses {

// The endpoint in address (length bytes), or the errno saying why not:
// EFAULT (none), EINVAL (shorter than a sockaddr_in), EAFNOSUPPORT (not
// AF_INET)
[[nodiscard]] std::expected<netsockets::Endpoint, int> endpoint_of(const sockaddr *address, socklen_t length);

// Whether address is AF_UNSPEC (connect's "no longer connected")
[[nodiscard]] bool is_unspecified(const sockaddr *address, socklen_t length);

// endpoint as a sockaddr_in into address, cut to *length bytes as POSIX
// has it; *length becomes a sockaddr_in's size. Nothing if either is null.
void fill(const netsockets::Endpoint &endpoint, sockaddr *address, socklen_t *length);

} // namespace qos::posix::socket_addresses
