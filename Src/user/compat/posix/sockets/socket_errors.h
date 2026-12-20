#pragma once

// netsockets' results as errno values, as Linux reports the same
// situations. Pure: errno.h and netsockets.h's types.
#include "qos/modules/netsockets.h"

namespace qos::posix::socket_errors {

// Sending a datagram (SENT: 0)
[[nodiscard]] int of(netsockets::SendResult result);

// A stream or listener call; connect's TIMED_OUT is ETIMEDOUT (the
// handshake gave up), every other call's EAGAIN (the wait ran out)
[[nodiscard]] int of(netsockets::StreamError error);
[[nodiscard]] int of_connect(netsockets::StreamError error);
// listen's NO_INTERFACE (the address isn't this host's) is EADDRNOTAVAIL
[[nodiscard]] int of_listen(netsockets::StreamError error);

// Receiving a datagram
[[nodiscard]] int of(netsockets::ReceiveError error);

} // namespace qos::posix::socket_errors
