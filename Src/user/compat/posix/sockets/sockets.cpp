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
//   out with close or shutdown(SHUT_RDWR).//
// The socket record, moving data, the descriptor operations and the
// options are in detail/.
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
#include "sockets/detail/socket_options.h"
#include "sockets/detail/socket_record.h"
#include "sockets/detail/socket_transfer.h"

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
	if (auto *kept = detail::number_option(*socket, level, name)) {
		const auto number = detail::int_option(value, length);
		if (!number) {
			return -1;
		}
		if (*number < 1) {
			return descriptors::failed(EINVAL);
		}
		*kept = *number;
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
	if (const auto *kept = detail::number_option(*socket, level, name)) {
		return detail::give_option(kept, sizeof(*kept), value, length);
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
