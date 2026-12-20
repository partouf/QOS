// Moving data (see socket_transfer.h)
#include "sockets/detail/socket_transfer.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "descriptors.h"
#include "sockets/local_sockets.h"
#include "sockets/sockets.h"
#include "sockets/socket_addresses.h"
#include "sockets/socket_errors.h"
#include "qos/modules/netsockets.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace qos::posix::sockets::detail {

namespace descriptors = qos::posix::descriptors;

// Where the search for a free port starts, for each socket anew (RFC 6056,
// algorithm 1): an off-path attacker can't guess a socket's port from the
// last one
std::uint32_t random_port_start()
{
	std::uint32_t start = 0;
	(void)getentropy(&start, sizeof(start));	// left 0 without entropy: still a valid start
	return start;
}
bool is_timed_out(const netsockets::StreamError error)
{
	return error == netsockets::StreamError::TIMED_OUT;
}

bool is_timed_out(const netsockets::ReceiveError error)
{
	return error == netsockets::ReceiveError::TIMED_OUT;
}

// A datagram socket's netsockets server socket, made now if it has none
// (on its bound endpoint, or any address and a free port): 0 or an errno
int open_datagram(Socket &socket)
{
	if (socket.stage == Stage::DATAGRAM_OPEN || socket.stage == Stage::DATAGRAM_CONNECTED) {
		return 0;
	}
	const auto port = open_on_port(socket.local, [&](const std::uint16_t port) {
		socket.datagram = netsockets::open_server({.local = {.address = socket.local.address, .port = port}});
		return socket.datagram != netsockets::Socket::NONE;
	});
	if (!port) {
		return EADDRINUSE;	// or the address isn't this host's: netsockets doesn't say which
	}
	socket.local.port = *port;
	socket.stage = Stage::DATAGRAM_OPEN;
	return 0;
}

// The next datagram into the socket's pending one (kept until taken): 0 or
// an errno
int fetch_datagram(Socket &socket, const bool is_nonblocking)
{
	if (socket.has_pending_datagram) {
		return 0;
	}
	if (const int error = open_datagram(socket); error != 0) {
		return error;
	}
	socket.pending.resize(netsockets::MAX_MESSAGE);
	const auto received = waiting(is_nonblocking, socket.receive_timeout_ms, [&](const std::uint32_t timeout_ms) {
		return netsockets::receive(socket.datagram, socket.pending, timeout_ms);
	});
	if (!received) {
		return qos::posix::socket_errors::of(received.error());
	}
	socket.pending_received = *received;
	socket.has_pending_datagram = true;
	return 0;
}

// More stream bytes after the pending ones (at most size): 0 (also at the
// end of the stream: has_ended) or an errno
int fetch_stream(Socket &socket, const bool is_nonblocking, const std::size_t size)
{
	if (socket.pending_offset == socket.pending.size()) {
		socket.pending.clear();
		socket.pending_offset = 0;
	}
	const auto old_size = socket.pending.size();
	socket.pending.resize(old_size + size);
	const auto got = waiting(is_nonblocking, socket.receive_timeout_ms, [&](const std::uint32_t timeout_ms) {
		return netsockets::read(socket.stream, std::span{socket.pending}.subspan(old_size), timeout_ms);
	});
	socket.pending.resize(old_size + (got ? *got : 0));
	if (!got) {
		return qos::posix::socket_errors::of(got.error());
	}
	if (*got == 0) {
		socket.has_ended = true;
	}
	return 0;
}

std::size_t take_pending(Socket &socket, const std::span<std::byte> into, const bool is_peek)
{
	const auto count = std::min(into.size(), pending_bytes(socket));
	std::memcpy(into.data(), socket.pending.data() + socket.pending_offset, count);
	if (!is_peek) {
		socket.pending_offset += count;
	}
	return count;
}

ssize_t receive_datagram(Socket &socket, const std::span<std::byte> into, const int flags, const bool is_nonblocking,
	sockaddr *from, socklen_t *from_length)
{
	if (const int error = fetch_datagram(socket, is_nonblocking); error != 0) {
		return descriptors::failed(error);
	}
	const auto size = socket.pending_received.size;
	const auto count = std::min<std::size_t>(into.size(), size);
	std::memcpy(into.data(), socket.pending.data(), count);
	qos::posix::socket_addresses::fill(socket.pending_received.source, from, from_length);
	if ((flags & MSG_PEEK) == 0) {
		socket.has_pending_datagram = false;
	}
	return (flags & MSG_TRUNC) != 0 ? size : count;
}

ssize_t receive_stream(Socket &socket, const std::span<std::byte> into, const int flags, const bool is_nonblocking,
	sockaddr *from, socklen_t *from_length)
{
	if (socket.stage == Stage::ENDED || socket.is_read_shut) {
		return 0;
	}
	if (socket.stage != Stage::CONNECTED) {
		return descriptors::failed(ENOTCONN);
	}
	const bool is_peek = (flags & MSG_PEEK) != 0;
	const bool waits_for_all = (flags & MSG_WAITALL) != 0 && !is_nonblocking && !is_peek;
	std::size_t count = take_pending(socket, into, is_peek);
	while (count < into.size() && (count == 0 || waits_for_all) && !socket.has_ended) {
		if (socket.pending_error != 0) {
			const int error = std::exchange(socket.pending_error, 0);
			return count != 0 ? static_cast<ssize_t>(count) : descriptors::failed(error);
		}
		if (is_peek) {
			if (const int error = fetch_stream(socket, is_nonblocking, into.size() - count); error != 0) {
				return count != 0 ? static_cast<ssize_t>(count) : descriptors::failed(error);
			}
			count = take_pending(socket, into, true);
			break;
		}
		const auto got = waiting(is_nonblocking, socket.receive_timeout_ms, [&](const std::uint32_t timeout_ms) {
			return netsockets::read(socket.stream, into.subspan(count), timeout_ms);
		});
		if (!got) {
			return count != 0 ? static_cast<ssize_t>(count)
					  : descriptors::failed(qos::posix::socket_errors::of(got.error()));
		}
		if (*got == 0) {
			socket.has_ended = true;
		}
		count += *got;
	}
	qos::posix::socket_addresses::fill(socket.remote, from, from_length);
	return static_cast<ssize_t>(count);
}

ssize_t receive(const descriptors::OpenFile file, const std::span<std::byte> into, const int flags, sockaddr *from, socklen_t *from_length)
{
	auto *socket = socket_of(file);
	if (socket == nullptr) {
		return -1;
	}
	if ((flags & MSG_OOB) != 0) {
		return descriptors::failed(EOPNOTSUPP);
	}
	const bool is_nonblocking = descriptors::is_nonblocking(file) || (flags & MSG_DONTWAIT) != 0;
	return socket->type == Type::DATAGRAM ? receive_datagram(*socket, into, flags, is_nonblocking, from, from_length)
					      : receive_stream(*socket, into, flags, is_nonblocking, from, from_length);
}

ssize_t send_datagram(Socket &socket, const std::span<const std::byte> data, const sockaddr *to,
	const socklen_t to_length)
{
	if (data.size() > netsockets::MAX_MESSAGE) {
		return descriptors::failed(EMSGSIZE);
	}
	netsockets::SendResult result;
	if (to == nullptr) {
		if (socket.stage != Stage::DATAGRAM_CONNECTED) {
			return descriptors::failed(EDESTADDRREQ);
		}
		result = netsockets::send(socket.datagram, data);
	} else {
		const auto endpoint = qos::posix::socket_addresses::endpoint_of(to, to_length);
		if (!endpoint) {
			return descriptors::failed(endpoint.error());
		}
		if (socket.stage == Stage::DATAGRAM_CONNECTED) {
			return descriptors::failed(EISCONN);	// a netsockets client socket sends to its remote only
		}
		if (const int error = open_datagram(socket); error != 0) {
			return descriptors::failed(error);
		}
		result = netsockets::send_to(socket.datagram, {.to = *endpoint, .from = {}}, data);
	}
	const int error = qos::posix::socket_errors::of(result);
	return error != 0 ? descriptors::failed(error) : static_cast<ssize_t>(data.size());
}

ssize_t send_stream(Socket &socket, const std::span<const std::byte> data, const bool is_nonblocking)
{
	if (socket.stage == Stage::ENDED || socket.is_write_shut) {
		return descriptors::failed(EPIPE);
	}
	if (socket.stage != Stage::CONNECTED) {
		return descriptors::failed(ENOTCONN);
	}
	std::size_t count = 0;
	while (count < data.size()) {
		const auto taken = waiting(is_nonblocking, socket.send_timeout_ms, [&](const std::uint32_t timeout_ms) {
			return netsockets::write(socket.stream, data.subspan(count), timeout_ms);
		});
		if (!taken) {
			if (count != 0) {
				break;	// what was written counts; the error shows at the next call
			}
			return descriptors::failed(qos::posix::socket_errors::of(taken.error()));
		}
		count += *taken;
	}
	return static_cast<ssize_t>(count);
}

ssize_t send(const descriptors::OpenFile file, const std::span<const std::byte> data, const int flags, const sockaddr *to,
	const socklen_t to_length)
{
	auto *socket = socket_of(file);
	if (socket == nullptr) {
		return -1;
	}
	if ((flags & MSG_OOB) != 0) {
		return descriptors::failed(EOPNOTSUPP);
	}
	const bool is_nonblocking = descriptors::is_nonblocking(file) || (flags & MSG_DONTWAIT) != 0;
	if (socket->type == Type::DATAGRAM) {
		return send_datagram(*socket, data, to, to_length);
	}
	if (to != nullptr && socket->stage != Stage::CONNECTED) {
		return descriptors::failed(ENOTCONN);	// a stream's address is connect's
	}
	return send_stream(*socket, data, is_nonblocking);
}


} // namespace qos::posix::sockets::detail
