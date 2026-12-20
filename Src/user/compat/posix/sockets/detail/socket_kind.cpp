// A socket as a kind of the descriptor table: its operations, OPERATIONS
#include "sockets/detail/socket_record.h"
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

// The descriptor table's operations on sockets
ssize_t socket_read(const descriptors::OpenFile file, const std::span<char> into)
{
	return receive(file, std::as_writable_bytes(into), 0, nullptr, nullptr);
}

ssize_t socket_write(const descriptors::OpenFile file, const std::span<const char> from)
{
	return send(file, std::as_bytes(from), 0, nullptr, 0);
}

int socket_close(const descriptors::OpenFile file)
{
	auto &socket = sockets[descriptors::index_of(file)];
	close_handles(socket);
	socket = {};
	return 0;
}

int socket_status(descriptors::OpenFile, struct stat *status)
{
	*status = {};
	status->st_mode = S_IFSOCK | S_IRUSR | S_IWUSR;
	return 0;
}

int socket_access_mode(descriptors::OpenFile)
{
	return O_RDWR;
}

short datagram_readiness(Socket &socket, const short events)
{
	short ready = events & POLLOUT;
	if ((events & POLLIN) != 0 && socket.stage != Stage::CREATED
		&& (socket.has_pending_datagram || fetch_datagram(socket, true) == 0)) {
		ready |= POLLIN;
	}
	return ready;
}

short stream_readiness(Socket &socket, const short events)
{
	switch (socket.stage) {
	case Stage::CREATED:
	case Stage::BOUND:
		return static_cast<short>((events & POLLOUT) | POLLHUP);	// as Linux says of an unconnected stream
	case Stage::ENDED:
		return static_cast<short>((events & POLLIN) | POLLHUP);
	case Stage::LISTENING:
		if ((events & POLLIN) != 0 && !socket.pending_accept) {
			const auto accepted = netsockets::accept(socket.listener, 0);
			if (accepted) {
				socket.pending_accept = *accepted;
			}
		}
		return socket.pending_accept ? static_cast<short>(events & POLLIN) : 0;
	default:
		break;
	}
	short ready = socket.is_write_shut ? 0 : static_cast<short>(events & POLLOUT);
	if ((events & POLLIN) == 0) {
		return ready;
	}
	if (pending_bytes(socket) == 0 && !socket.has_ended && socket.pending_error == 0 && !socket.is_read_shut) {
		if (const int error = fetch_stream(socket, true, PREFETCH_SIZE); error != 0 && error != EAGAIN) {
			socket.pending_error = error;
		}
	}
	if (socket.pending_error != 0) {
		ready |= POLLIN | POLLERR | POLLHUP;
	} else if (pending_bytes(socket) != 0 || socket.has_ended || socket.is_read_shut) {
		ready |= POLLIN;
	}
	return ready;
}

short socket_readiness(const descriptors::OpenFile file, const short events)
{
	auto &socket = sockets[descriptors::index_of(file)];
	return socket.type == Type::DATAGRAM ? datagram_readiness(socket, events) : stream_readiness(socket, events);
}

// The netsockets socket, stream or listener whose change may make it ready
descriptors::WaitThrough socket_wait_on(const descriptors::OpenFile file, const short events, ::sockets::WaitFor &target)
{
	const auto &socket = sockets[descriptors::index_of(file)];
	const std::uint32_t wanted = ((events & POLLIN) != 0 ? ::sockets::READABLE : 0)
		| ((events & POLLOUT) != 0 ? ::sockets::WRITABLE : 0);
	if (socket.type == Type::DATAGRAM && socket.datagram != netsockets::Socket::NONE) {
		target = {::sockets::Kind::DATAGRAM, static_cast<std::uint32_t>(socket.datagram), wanted, 0};
		return descriptors::WaitThrough::NETSOCKETS;
	}
	if (socket.stage == Stage::LISTENING) {
		target = {::sockets::Kind::LISTENER, static_cast<std::uint32_t>(socket.listener), ::sockets::READABLE, 0};
		return descriptors::WaitThrough::NETSOCKETS;
	}
	if (socket.stage == Stage::CONNECTED) {
		target = {::sockets::Kind::STREAM, static_cast<std::uint32_t>(socket.stream), wanted, 0};
		return descriptors::WaitThrough::NETSOCKETS;
	}
	return descriptors::WaitThrough::NOTHING;
}

constinit const descriptors::Operations OPERATIONS{
	.read = socket_read,
	.write = socket_write,
	.close = socket_close,
	.seek = nullptr,
	.status = socket_status,
	.access_mode = socket_access_mode,
	.readiness = socket_readiness,
	.is_terminal = nullptr,
	.wait_on = socket_wait_on,
};


} // namespace qos::posix::sockets::detail
