// Sockets (<sys/socket.h>): BSD sockets as a kind of the descriptor table
// (descriptors.h), on the module netsockets (qos/modules/netsockets.h),
// IPv4 only. Docs/PosixSockets.md has the design; in short:
//
// - Lazy: POSIX makes a socket first and says what it is later; a
//   netsockets handle is made by the call that settles it (bind or the
//   first send/receive of a datagram socket, listen, connect, accept).
// - Free ports (bind to port 0, an unbound datagram socket, a listener
//   without a port) are chosen here, from 49152 up, from a random start
//   for each socket, so the socket's port is always known (getsockname).
//   A stream's local endpoint comes from netsockets (StreamInfo), its
//   port from netstack, chosen the same way.
// - Waiting: netsockets' calls take a timeout; O_NONBLOCK is 0 (EAGAIN),
//   SO_RCVTIMEO/SO_SNDTIMEO theirs, else a loop of waits. A non-blocking
//   connect connects at once (blocking) and succeeds.
// - Readiness (poll, select: readiness.cpp) asks without waiting: a
//   datagram, stream bytes or a stream accepted that way are kept here for
//   the call that wants them (as MSG_PEEK's are).
// - shutdown(SHUT_WR) can't send the end of the stream while reading goes
//   on (netsockets has no half close): it only stops writing; the end goes
//   out with close or shutdown(SHUT_RDWR).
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

enum class Type : std::uint8_t {
	DATAGRAM,
	STREAM,
};

enum class Stage : std::uint8_t {
	CREATED,		// socket(): nothing in netsockets yet
	BOUND,			// a stream after bind(): the local endpoint kept for listen or connect
	DATAGRAM_OPEN,		// a netsockets server socket: from anyone, to anywhere
	DATAGRAM_CONNECTED,	// a netsockets client socket: one remote endpoint
	LISTENING,
	CONNECTED,		// a stream
	ENDED,			// a stream after shutdown(SHUT_RDWR): reads give 0, writes EPIPE
};

constexpr std::uint32_t WAIT_STEP_MS = 1000;	// waiting for good is a loop of these
constexpr std::uint32_t FIRST_FREE_PORT = 49152;
constexpr std::uint32_t PORT_TRIES = 64;
constexpr std::size_t PREFETCH_SIZE = 4096;	// stream bytes a readiness test takes in at most
constexpr int DEFAULT_BUFFER_SIZE = 65536;	// what SO_RCVBUF and SO_SNDBUF say until set

struct Socket {
	Type type = Type::DATAGRAM;
	Stage stage = Stage::CREATED;
	netsockets::Endpoint local{};
	netsockets::Endpoint remote{};
	netsockets::Socket datagram = netsockets::Socket::NONE;
	netsockets::Listener listener = netsockets::Listener::NONE;
	netsockets::Stream stream = netsockets::Stream::NONE;
	std::uint32_t receive_timeout_ms = 0;	// 0: for good
	std::uint32_t send_timeout_ms = 0;
	int pending_error = 0;			// SO_ERROR: from a readiness test
	bool is_read_shut = false;
	bool is_write_shut = false;
	bool has_ended = false;			// the peer's end of the stream, seen ahead
	bool reuse_address = false;
	bool broadcast = false;
	bool keep_alive = false;
	bool no_delay = false;
	int receive_buffer = DEFAULT_BUFFER_SIZE;
	int send_buffer = DEFAULT_BUFFER_SIZE;
	// taken in ahead of the call that wants it (a readiness test, MSG_PEEK)
	std::vector<std::byte> pending;		// stream bytes from pending_offset, or one datagram
	std::size_t pending_offset = 0;
	bool has_pending_datagram = false;
	netsockets::Received pending_received{};
	std::optional<netsockets::StreamInfo> pending_accept;
};

constinit std::array<Socket, descriptors::DESCRIPTOR_COUNT> sockets{};	// by open file

extern const descriptors::Operations OPERATIONS;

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

// Where the search for a free port starts, for each socket anew (RFC 6056,
// algorithm 1): an off-path attacker can't guess a socket's port from the
// last one
std::uint32_t random_port_start()
{
	std::uint32_t start = 0;
	(void)getentropy(&start, sizeof(start));	// left 0 without entropy: still a valid start
	return start;
}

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

bool is_timed_out(const netsockets::StreamError error)
{
	return error == netsockets::StreamError::TIMED_OUT;
}

bool is_timed_out(const netsockets::ReceiveError error)
{
	return error == netsockets::ReceiveError::TIMED_OUT;
}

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

// An int option's value (length checked): nothing with errno EINVAL/EFAULT
std::optional<int> int_option(const void *value, const socklen_t length)
{
	if (value == nullptr) {
		descriptors::failed(EFAULT);
		return std::nullopt;
	}
	if (length < sizeof(int)) {
		descriptors::failed(EINVAL);
		return std::nullopt;
	}
	int number;
	std::memcpy(&number, value, sizeof(number));
	return number;
}

// value (size bytes) into an option's buffer, cut to *length
int give_option(const void *value, const std::size_t size, void *into, socklen_t *length)
{
	if (into == nullptr || length == nullptr) {
		return descriptors::failed(EFAULT);
	}
	std::memcpy(into, value, std::min<std::size_t>(*length, size));
	*length = static_cast<socklen_t>(std::min<std::size_t>(*length, size));
	return 0;
}

std::uint32_t milliseconds_of(const timeval &time)
{
	if (time.tv_sec < 0 || time.tv_usec < 0) {
		return 0;
	}
	const auto ms = static_cast<std::uint64_t>(time.tv_sec) * 1000 + static_cast<std::uint64_t>(time.tv_usec) / 1000;
	if (ms == 0 && time.tv_usec != 0) {
		return 1;	// less than a millisecond is still a timeout, not "for good"
	}
	return static_cast<std::uint32_t>(std::min<std::uint64_t>(ms, 0xFFFFFFFF));
}

timeval timeval_of(const std::uint32_t ms)
{
	return timeval{.tv_sec = static_cast<time_t>(ms / 1000), .tv_usec = static_cast<suseconds_t>(ms % 1000 * 1000)};
}

// The socket's flag an option sets (SOL_SOCKET or IPPROTO_TCP), nullptr if it isn't one
bool *flag_option(Socket &socket, const int level, const int name)
{
	if (level == SOL_SOCKET) {
		switch (name) {
		case SO_REUSEADDR:
		case SO_REUSEPORT:
			return &socket.reuse_address;
		case SO_BROADCAST:
			return &socket.broadcast;
		case SO_KEEPALIVE:
			return &socket.keep_alive;
		default:
			return nullptr;
		}
	}
	return level == IPPROTO_TCP && name == TCP_NODELAY ? &socket.no_delay : nullptr;
}

} // namespace qos::posix::sockets::detail

int socket(const int domain, const int type, const int protocol)
{
	namespace detail = qos::posix::sockets::detail;
	namespace descriptors = qos::posix::descriptors;
	if (domain == AF_UNIX) {
		return qos::posix::local_sockets::socket(type, protocol);
	}
	if (domain != AF_INET) {
		return descriptors::failed(EAFNOSUPPORT);
	}
	const int kind = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (kind != SOCK_STREAM && kind != SOCK_DGRAM) {
		return descriptors::failed(kind == SOCK_RAW ? EPROTONOSUPPORT : EINVAL);
	}
	if (protocol != 0 && protocol != (kind == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP)) {
		return descriptors::failed(EPROTONOSUPPORT);
	}
	const int fd = descriptors::allocate(detail::OPERATIONS);
	if (fd < 0) {
		return fd;
	}
	const auto file = descriptors::open_file_of(fd);
	auto &socket = detail::sockets[descriptors::index_of(file)];
	socket = {};
	socket.type = kind == SOCK_STREAM ? detail::Type::STREAM : detail::Type::DATAGRAM;
	descriptors::set_nonblocking(file, (type & SOCK_NONBLOCK) != 0);
	return fd;
}

int bind(const int fd, const struct sockaddr *address, const socklen_t length)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::bind(fd, address, length);
	}
	namespace detail = qos::posix::sockets::detail;
	namespace descriptors = qos::posix::descriptors;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	const auto endpoint = qos::posix::socket_addresses::endpoint_of(address, length);
	if (!endpoint) {
		return descriptors::failed(endpoint.error());
	}
	if (socket->stage != detail::Stage::CREATED) {
		return descriptors::failed(EINVAL);
	}
	socket->local = *endpoint;
	if (socket->type == detail::Type::STREAM) {
		socket->stage = detail::Stage::BOUND;	// listen or connect makes the handle
		return 0;
	}
	if (const int error = detail::open_datagram(*socket); error != 0) {
		socket->local = {};
		return descriptors::failed(error);
	}
	return 0;
}

namespace qos::posix::sockets {

std::expected<std::optional<netsockets::ConnectSetup>, int> begin_connect(const int fd, const struct sockaddr *address,
	const socklen_t length)
{
	namespace detail = qos::posix::sockets::detail;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return std::unexpected{errno};
	}
	if (socket->type == detail::Type::DATAGRAM) {
		// a new remote (or none, AF_UNSPEC) replaces the old: a new handle on the same local port
		const bool is_disconnect = qos::posix::socket_addresses::is_unspecified(address, length);
		const auto endpoint = qos::posix::socket_addresses::endpoint_of(address, length);
		if (!is_disconnect && !endpoint) {
			return std::unexpected{endpoint.error()};
		}
		detail::close_handles(*socket);
		socket->has_pending_datagram = false;
		socket->remote = {};
		socket->stage = detail::Stage::CREATED;
		if (is_disconnect) {
			if (socket->local.port != 0 && detail::open_datagram(*socket) != 0) {
				return std::unexpected{EADDRINUSE};
			}
			return std::nullopt;
		}
		const auto port = detail::open_on_port(socket->local, [&](const std::uint16_t port) {
			socket->datagram = netsockets::open_client(
				{.remote = *endpoint, .local = {.address = socket->local.address, .port = port}});
			return socket->datagram != netsockets::Socket::NONE;
		});
		if (!port) {
			return std::unexpected{EADDRINUSE};
		}
		socket->local.port = *port;
		socket->remote = *endpoint;
		socket->stage = detail::Stage::DATAGRAM_CONNECTED;
		return std::nullopt;
	}
	const auto endpoint = qos::posix::socket_addresses::endpoint_of(address, length);
	if (!endpoint) {
		return std::unexpected{endpoint.error()};
	}
	if (socket->stage == detail::Stage::LISTENING) {
		return std::unexpected{EINVAL};
	}
	if (socket->stage != detail::Stage::CREATED && socket->stage != detail::Stage::BOUND) {
		return std::unexpected{EISCONN};
	}
	return netsockets::ConnectSetup{.remote = *endpoint, .local = socket->local, .timeout_ms = socket->send_timeout_ms};
}

int end_connect(const int fd, const std::expected<netsockets::StreamInfo, netsockets::StreamError> &info)
{
	namespace detail = qos::posix::sockets::detail;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr || (socket->stage != detail::Stage::CREATED && socket->stage != detail::Stage::BOUND)) {
		if (info) {
			static_cast<void>(netsockets::abort_stream(info->stream));	// closed (or connected) meanwhile
		}
		return socket == nullptr ? errno : EISCONN;
	}
	if (!info) {
		return qos::posix::socket_errors::of_connect(info.error());
	}
	socket->stream = info->stream;
	socket->local = info->local;
	socket->remote = info->remote;
	socket->stage = detail::Stage::CONNECTED;
	return 0;
}

} // namespace qos::posix::sockets

int connect(const int fd, const struct sockaddr *address, const socklen_t length)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::connect(fd, address, length);
	}
	namespace sockets = qos::posix::sockets;
	namespace descriptors = qos::posix::descriptors;
	const auto setup = sockets::begin_connect(fd, address, length);
	if (!setup) {
		return descriptors::failed(setup.error());
	}
	if (!*setup) {
		return 0;	// a datagram socket: done
	}
	// blocking also with O_NONBLOCK: it is then done at once rather than "in progress"
	const int error = sockets::end_connect(fd, netsockets::connect(**setup));
	return error == 0 ? 0 : descriptors::failed(error);
}

int listen(const int fd, const int backlog)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::listen(fd);
	}
	namespace detail = qos::posix::sockets::detail;
	namespace descriptors = qos::posix::descriptors;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (socket->type != detail::Type::STREAM) {
		return descriptors::failed(EOPNOTSUPP);
	}
	if (socket->stage == detail::Stage::LISTENING) {
		return 0;
	}
	if (socket->stage != detail::Stage::CREATED && socket->stage != detail::Stage::BOUND) {
		return descriptors::failed(EINVAL);
	}
	const auto queue = static_cast<std::uint16_t>(std::clamp(backlog, 1, SOMAXCONN));	// capped, as Linux does
	// another port only when this one is taken: any other reason holds for all
	auto refused = netsockets::StreamError::ADDRESS_IN_USE;
	const auto port = detail::open_on_port(socket->local, [&](const std::uint16_t port) {
		if (refused != netsockets::StreamError::ADDRESS_IN_USE) {
			return false;
		}
		const auto listener = netsockets::listen({.local = {.address = socket->local.address, .port = port}, .backlog = queue});
		if (!listener) {
			refused = listener.error();
			return false;
		}
		socket->listener = *listener;
		return true;
	});
	if (!port) {
		return descriptors::failed(qos::posix::socket_errors::of_listen(refused));
	}
	socket->local.port = *port;
	socket->stage = detail::Stage::LISTENING;
	return 0;
}

int accept4(const int fd, struct sockaddr *__restrict address, socklen_t *__restrict length, const int flags)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::accept(fd, address, length, flags);
	}
	namespace detail = qos::posix::sockets::detail;
	namespace descriptors = qos::posix::descriptors;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (socket->type != detail::Type::STREAM) {
		return descriptors::failed(EOPNOTSUPP);
	}
	if (socket->stage != detail::Stage::LISTENING || (flags & ~(SOCK_NONBLOCK | SOCK_CLOEXEC)) != 0) {
		return descriptors::failed(EINVAL);
	}
	const int accepted_fd = descriptors::allocate(detail::OPERATIONS);	// first: no stream taken without a number for it
	if (accepted_fd < 0) {
		return accepted_fd;
	}
	netsockets::StreamInfo info;
	if (socket->pending_accept) {
		info = *socket->pending_accept;
		socket->pending_accept.reset();
	} else {
		const auto got = detail::waiting(descriptors::is_nonblocking(descriptors::open_file_of(fd)), socket->receive_timeout_ms,
			[&](const std::uint32_t timeout_ms) { return netsockets::accept(socket->listener, timeout_ms); });
		if (!got) {
			descriptors::release(accepted_fd);
			return descriptors::failed(qos::posix::socket_errors::of(got.error()));
		}
		info = *got;
	}
	auto &accepted = detail::sockets[descriptors::index_of(descriptors::open_file_of(accepted_fd))];
	accepted = {};
	accepted.type = detail::Type::STREAM;
	accepted.stage = detail::Stage::CONNECTED;
	accepted.stream = info.stream;
	accepted.local = info.local;
	accepted.remote = info.remote;
	descriptors::set_nonblocking(descriptors::open_file_of(accepted_fd), (flags & SOCK_NONBLOCK) != 0);
	qos::posix::socket_addresses::fill(info.remote, address, length);
	return accepted_fd;
}

int accept(const int fd, struct sockaddr *__restrict address, socklen_t *__restrict length)
{
	return accept4(fd, address, length, 0);
}

ssize_t send(const int fd, const void *data, const size_t size, const int flags)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::send(fd, std::span{static_cast<const std::byte *>(data), size}, flags);
	}
	return qos::posix::sockets::detail::send(qos::posix::descriptors::open_file_of(fd), std::span{static_cast<const std::byte *>(data), size}, flags, nullptr, 0);
}

ssize_t sendto(const int fd, const void *data, const size_t size, const int flags, const struct sockaddr *to,
	const socklen_t to_length)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::send(fd, std::span{static_cast<const std::byte *>(data), size}, flags);
	}
	return qos::posix::sockets::detail::send(qos::posix::descriptors::open_file_of(fd), std::span{static_cast<const std::byte *>(data), size}, flags, to, to_length);
}

ssize_t recv(const int fd, void *buffer, const size_t size, const int flags)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::receive(fd, std::span{static_cast<std::byte *>(buffer), size}, flags);
	}
	return qos::posix::sockets::detail::receive(qos::posix::descriptors::open_file_of(fd), std::span{static_cast<std::byte *>(buffer), size}, flags, nullptr,
		nullptr);
}

ssize_t recvfrom(const int fd, void *__restrict buffer, const size_t size, const int flags, struct sockaddr *__restrict from,
	socklen_t *__restrict from_length)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::receive(fd, std::span{static_cast<std::byte *>(buffer), size}, flags);
	}
	return qos::posix::sockets::detail::receive(qos::posix::descriptors::open_file_of(fd), std::span{static_cast<std::byte *>(buffer), size}, flags, from,
		from_length);
}

// The message's buffers gathered into one and sent as one (a datagram
// stays one datagram); no control data (msg_controllen is ignored) but on
// local sockets (SCM_RIGHTS: local_sockets.cpp)
ssize_t sendmsg(const int fd, const struct msghdr *message, const int flags)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::sendmsg(fd, message, flags);
	}
	namespace descriptors = qos::posix::descriptors;
	if (message == nullptr || message->msg_iovlen < 0 || (message->msg_iovlen > 0 && message->msg_iov == nullptr)) {
		return descriptors::failed(message == nullptr ? EFAULT : EINVAL);
	}
	std::vector<std::byte> data;
	for (int i = 0; i < message->msg_iovlen; ++i) {
		const auto *part = static_cast<const std::byte *>(message->msg_iov[i].iov_base);
		data.insert(data.end(), part, part + message->msg_iov[i].iov_len);
	}
	return qos::posix::sockets::detail::send(qos::posix::descriptors::open_file_of(fd), data, flags, static_cast<const sockaddr *>(message->msg_name),
		message->msg_namelen);
}

// Received into one buffer as long as the message's, then spread over its
// buffers; no control data (msg_controllen 0) but on local sockets,
// msg_flags MSG_TRUNC if a datagram didn't fit
ssize_t recvmsg(const int fd, struct msghdr *message, const int flags)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::recvmsg(fd, message, flags);
	}
	namespace descriptors = qos::posix::descriptors;
	if (message == nullptr || message->msg_iovlen < 0 || (message->msg_iovlen > 0 && message->msg_iov == nullptr)) {
		return descriptors::failed(message == nullptr ? EFAULT : EINVAL);
	}
	std::size_t size = 0;
	for (int i = 0; i < message->msg_iovlen; ++i) {
		size += message->msg_iov[i].iov_len;
	}
	std::vector<std::byte> buffer(size);
	auto *from = static_cast<sockaddr *>(message->msg_name);
	const auto received = qos::posix::sockets::detail::receive(qos::posix::descriptors::open_file_of(fd), buffer, flags | MSG_TRUNC, from,
		from != nullptr ? &message->msg_namelen : nullptr);
	if (received < 0) {
		return received;
	}
	const auto kept = std::min<std::size_t>(static_cast<std::size_t>(received), size);
	std::size_t at = 0;
	for (int i = 0; i < message->msg_iovlen && at < kept; ++i) {
		const auto part = std::min(message->msg_iov[i].iov_len, kept - at);
		std::memcpy(message->msg_iov[i].iov_base, buffer.data() + at, part);
		at += part;
	}
	message->msg_controllen = 0;
	message->msg_flags = static_cast<std::size_t>(received) > size ? MSG_TRUNC : 0;
	return (flags & MSG_TRUNC) != 0 ? received : static_cast<ssize_t>(kept);
}

// Local ones only (AF_UNIX streams)
int socketpair(const int domain, const int type, const int protocol, int fds[2])
{
	if (domain != AF_UNIX) {
		return qos::posix::descriptors::failed(EOPNOTSUPP);
	}
	return qos::posix::local_sockets::socketpair(type, protocol, fds);
}

int shutdown(const int fd, const int how)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::shutdown(fd, how);
	}
	namespace detail = qos::posix::sockets::detail;
	namespace descriptors = qos::posix::descriptors;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (how != SHUT_RD && how != SHUT_WR && how != SHUT_RDWR) {
		return descriptors::failed(EINVAL);
	}
	if (socket->type != detail::Type::STREAM || (socket->stage != detail::Stage::CONNECTED && socket->stage != detail::Stage::ENDED)) {
		return descriptors::failed(ENOTCONN);
	}
	if (how == SHUT_RDWR) {
		detail::close_handles(*socket);	// the end of the stream goes out
		socket->stage = detail::Stage::ENDED;
		return 0;
	}
	if (how == SHUT_RD) {
		socket->is_read_shut = true;
		socket->pending.clear();
		socket->pending_offset = 0;
	} else {
		socket->is_write_shut = true;	// no half close in netsockets: the end goes out at close
	}
	return 0;
}

int getsockname(const int fd, struct sockaddr *__restrict address, socklen_t *__restrict length)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::getsockname(fd, address, length);
	}
	namespace detail = qos::posix::sockets::detail;
	namespace descriptors = qos::posix::descriptors;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (address == nullptr || length == nullptr) {
		return descriptors::failed(EFAULT);
	}
	qos::posix::socket_addresses::fill(socket->local, address, length);
	return 0;
}

int getpeername(const int fd, struct sockaddr *__restrict address, socklen_t *__restrict length)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::getpeername(fd, address, length);
	}
	namespace detail = qos::posix::sockets::detail;
	namespace descriptors = qos::posix::descriptors;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (socket->stage != detail::Stage::CONNECTED && socket->stage != detail::Stage::DATAGRAM_CONNECTED) {
		return descriptors::failed(ENOTCONN);
	}
	if (address == nullptr || length == nullptr) {
		return descriptors::failed(EFAULT);
	}
	qos::posix::socket_addresses::fill(socket->remote, address, length);
	return 0;
}

int setsockopt(const int fd, const int level, const int name, const void *value, const socklen_t length)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::setsockopt(fd, level, name, value, length);
	}
	namespace detail = qos::posix::sockets::detail;
	namespace descriptors = qos::posix::descriptors;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (auto *flag = detail::flag_option(*socket, level, name)) {
		const auto number = detail::int_option(value, length);
		if (!number) {
			return -1;
		}
		*flag = *number != 0;
		return 0;
	}
	if (level != SOL_SOCKET) {
		return descriptors::failed(ENOPROTOOPT);
	}
	switch (name) {
	case SO_RCVBUF:
	case SO_SNDBUF: {
		const auto number = detail::int_option(value, length);
		if (!number) {
			return -1;
		}
		(name == SO_RCVBUF ? socket->receive_buffer : socket->send_buffer) = *number;	// kept, not used: netstack's sizes are etc/tcp.conf's
		return 0;
	}
	case SO_RCVTIMEO:
	case SO_SNDTIMEO: {
		if (value == nullptr || length < sizeof(timeval)) {
			return descriptors::failed(value == nullptr ? EFAULT : EINVAL);
		}
		timeval time;
		std::memcpy(&time, value, sizeof(time));
		(name == SO_RCVTIMEO ? socket->receive_timeout_ms : socket->send_timeout_ms) = detail::milliseconds_of(time);
		return 0;
	}
	case SO_LINGER:
		return value != nullptr && length >= sizeof(linger) ? 0 : descriptors::failed(EINVAL);	// accepted, no effect
	case SO_RCVLOWAT:
	case SO_SNDLOWAT:	// accepted, no effect: data counts as there from its first byte (nginx's send_lowat)
		return detail::int_option(value, length) ? 0 : -1;
	default:
		return descriptors::failed(ENOPROTOOPT);
	}
}

int getsockopt(const int fd, const int level, const int name, void *__restrict value, socklen_t *__restrict length)
{
	if (qos::posix::local_sockets::is_local(fd)) {
		return qos::posix::local_sockets::getsockopt(fd, level, name, value, length);
	}
	namespace detail = qos::posix::sockets::detail;
	namespace descriptors = qos::posix::descriptors;
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (const auto *flag = detail::flag_option(*socket, level, name)) {
		const int number = *flag ? 1 : 0;
		return detail::give_option(&number, sizeof(number), value, length);
	}
	if (level != SOL_SOCKET) {
		return descriptors::failed(ENOPROTOOPT);
	}
	int number = 0;
	switch (name) {
	case SO_TYPE:
		number = socket->type == detail::Type::STREAM ? SOCK_STREAM : SOCK_DGRAM;
		break;
	case SO_ERROR:
		number = std::exchange(socket->pending_error, 0);
		break;
	case SO_ACCEPTCONN:
		number = socket->stage == detail::Stage::LISTENING ? 1 : 0;
		break;
	case SO_RCVBUF:
		number = socket->receive_buffer;
		break;
	case SO_SNDBUF:
		number = socket->send_buffer;
		break;
	case SO_RCVTIMEO:
	case SO_SNDTIMEO: {
		const auto time = detail::timeval_of(name == SO_RCVTIMEO ? socket->receive_timeout_ms : socket->send_timeout_ms);
		return detail::give_option(&time, sizeof(time), value, length);
	}
	case SO_LINGER: {
		const linger none{};
		return detail::give_option(&none, sizeof(none), value, length);
	}
	default:
		return descriptors::failed(ENOPROTOOPT);
	}
	return detail::give_option(&number, sizeof(number), value, length);
}
