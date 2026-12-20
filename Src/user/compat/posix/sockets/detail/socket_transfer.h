// Moving data: ports, waiting as the descriptor wants, datagrams and
// stream bytes taken in ahead, receiving and sending (socket_transfer.cpp)
#pragma once

#include "sockets/detail/socket_record.h"

#include <sys/socket.h>

#include <cstdint>
#include <optional>
#include <span>

namespace qos::posix::sockets::detail {

namespace descriptors = qos::posix::descriptors;

std::uint32_t random_port_start();

// open(port) with local's port, or with free ports until one works: the
// port it worked with, or nothing
template <typename Open>
std::optional<std::uint16_t> open_on_port(const netsockets::Endpoint &local, Open open)
{
	if (local.port != 0) {
		return open(local.port) ? std::optional{local.port} : std::nullopt;
	}
	const auto start = random_port_start();
	for (std::uint32_t i = 0; i < PORT_TRIES; ++i) {
		const auto port = static_cast<std::uint16_t>(FIRST_FREE_PORT + (start + i) % (65536 - FIRST_FREE_PORT));
		if (open(port)) {
			return port;
		}
	}
	return std::nullopt;
}
bool is_timed_out(const netsockets::StreamError error);
bool is_timed_out(const netsockets::ReceiveError error);
int open_datagram(Socket &socket);
int fetch_datagram(Socket &socket, const bool is_nonblocking);
int fetch_stream(Socket &socket, const bool is_nonblocking, const std::size_t size);
std::size_t take_pending(Socket &socket, const std::span<std::byte> into, const bool is_peek);
ssize_t receive_datagram(Socket &socket, const std::span<std::byte> into, const int flags, const bool is_nonblocking,
	sockaddr *from, socklen_t *from_length);
ssize_t receive_stream(Socket &socket, const std::span<std::byte> into, const int flags, const bool is_nonblocking,
	sockaddr *from, socklen_t *from_length);
ssize_t receive(const descriptors::OpenFile file, const std::span<std::byte> into, const int flags, sockaddr *from, socklen_t *from_length);
ssize_t send_datagram(Socket &socket, const std::span<const std::byte> data, const sockaddr *to,
	const socklen_t to_length);
ssize_t send_stream(Socket &socket, const std::span<const std::byte> data, const bool is_nonblocking);
ssize_t send(const descriptors::OpenFile file, const std::span<const std::byte> data, const int flags, const sockaddr *to,
	const socklen_t to_length);

// call(timeout_ms) as long as the descriptor wants: once with 0 when
// non-blocking, once with the socket's timeout if it has one, else until
// it gives something other than "timed out"
template <typename Call>
auto waiting(const bool is_nonblocking, const std::uint32_t timeout_ms, Call call)
{
	if (is_nonblocking) {
		return call(0);
	}
	if (timeout_ms != 0) {
		return call(timeout_ms);
	}
	for (;;) {
		auto result = call(WAIT_STEP_MS);
		if (result || !is_timed_out(result.error())) {
			return result;
		}
	}
}

} // namespace qos::posix::sockets::detail
