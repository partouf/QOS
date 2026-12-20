// A socket of the descriptor table (see socket_record.h)
#include "sockets/detail/socket_record.h"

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

constinit std::array<Socket, descriptors::DESCRIPTOR_COUNT> sockets{};

// The socket file, or nullptr with errno EBADF (not open) or ENOTSOCK
Socket *socket_of(const descriptors::OpenFile file)
{
	const auto *operations = descriptors::operations_of(file);
	if (operations == nullptr) {
		descriptors::failed(EBADF);
		return nullptr;
	}
	if (operations != &OPERATIONS) {
		descriptors::failed(ENOTSOCK);
		return nullptr;
	}
	return &sockets[descriptors::index_of(file)];
}

Socket *socket_of(const int fd)
{
	return socket_of(descriptors::open_file_of(fd));
}

std::size_t pending_bytes(const Socket &socket)
{
	return socket.has_pending_datagram ? 0 : socket.pending.size() - socket.pending_offset;
}

void close_handles(Socket &socket)
{
	if (socket.datagram != netsockets::Socket::NONE) {
		netsockets::close(socket.datagram);
	}
	if (socket.listener != netsockets::Listener::NONE) {
		netsockets::close_listener(socket.listener);
	}
	if (socket.stream != netsockets::Stream::NONE) {
		netsockets::close_stream(socket.stream);
	}
	if (socket.pending_accept) {
		netsockets::close_stream(socket.pending_accept->stream);
	}
	socket.datagram = netsockets::Socket::NONE;
	socket.listener = netsockets::Listener::NONE;
	socket.stream = netsockets::Stream::NONE;
	socket.pending_accept.reset();
}

} // namespace qos::posix::sockets::detail
