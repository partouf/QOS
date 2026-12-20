// Local sockets (see local_sockets.h). In short:
// - bind takes the name in fs at once (fs::listen: EADDRINUSE there, as
//   Linux); listen only lets accept take what comes. connect is
//   fs::open_socket.
// - Waiting: fs's calls never wait; a blocking call waits with
//   fs::wait_sockets (SO_RCVTIMEO/SO_SNDTIMEO its limit), O_NONBLOCK and
//   MSG_DONTWAIT give EAGAIN.
// - SCM_RIGHTS: what a descriptor passes as (fs::Passed): a memfd its
//   token for another program, a connected socket its stream, a listening
//   one its listener; received, each becomes a new descriptor. Things that
//   don't fit the control buffer are dropped (MSG_CTRUNC).
// - No MSG_PEEK (fs can't look without taking), no MSG_WAITALL (a receive
//   stops at passed things), no half close (as netsockets: shutdown only
//   stops this side).
// - SOCK_SEQPACKET on fs's streams: each message a 4-byte length and its
//   bytes, passed things with the length's first byte. A send is one whole
//   message (once begun it is finished, also without blocking: EAGAIN only
//   while nothing went out); a receive one whole message (what doesn't fit
//   is dropped: MSG_TRUNC). That a socket is one travels with it when it is
//   passed (fs::Passed::pages, which fs leaves alone for streams and
//   listeners: PACKETS).//
// The record and what the calls share, and passing descriptors and
// SOCK_SEQPACKET messages, are in detail/.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "descriptors.h"
#include "sockets/local_sockets.h"
#include "shared_memory.h"
#include "qos/modules/fs.h"
#include "qos/modules/sockets.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "sockets/detail/local_record.h"
#include "sockets/detail/local_transfer.h"

namespace qos::posix::local_sockets::detail {

namespace descriptors = qos::posix::descriptors;

// The descriptor table's operations
ssize_t local_read(const descriptors::OpenFile file, const std::span<char> into)
{
	std::uint32_t count = 0;
	bool is_cut = false;
	return receive_passing(file, std::as_writable_bytes(into), 0, {}, count, is_cut);
}

ssize_t local_write(const descriptors::OpenFile file, const std::span<const char> from)
{
	return send_passing(file, std::as_bytes(from), 0, {});
}

int local_close(const descriptors::OpenFile file)
{
	auto &socket = socket_at(file);
	close_handles(socket);
	socket = {};
	return 0;
}

int local_status(descriptors::OpenFile, struct stat *status)
{
	*status = {};
	status->st_mode = S_IFSOCK | S_IRUSR | S_IWUSR;
	return 0;
}

int local_access_mode(descriptors::OpenFile)
{
	return O_RDWR;
}

std::uint32_t wanted_of(const short events)
{
	return ((events & POLLIN) != 0 ? ::sockets::READABLE : 0) | ((events & POLLOUT) != 0 ? ::sockets::WRITABLE : 0);
}

short local_readiness(const descriptors::OpenFile file, const short events)
{
	const auto &socket = socket_at(file);
	switch (socket.stage) {
	case Stage::CREATED:
	case Stage::BOUND:
		return static_cast<short>((events & POLLOUT) | POLLHUP);	// as Linux says of an unconnected stream
	case Stage::ENDED:
		return static_cast<short>((events & POLLIN) | POLLHUP);
	case Stage::LISTENING:
		return (events & POLLIN) != 0
			&& ready(::sockets::Kind::LISTENER, static_cast<std::uint32_t>(socket.listener), ::sockets::READABLE, 0) != 0
			? POLLIN : 0;
	case Stage::CONNECTED:
		break;
	}
	const auto now = ready(::sockets::Kind::STREAM, static_cast<std::uint32_t>(socket.stream), wanted_of(events), 0);
	short result = (now & ::sockets::READABLE) != 0 || socket.is_read_shut ? static_cast<short>(events & POLLIN) : 0;
	if ((now & ::sockets::WRITABLE) != 0 && !socket.is_write_shut) {
		result |= static_cast<short>(events & POLLOUT);
	}
	return result;
}

descriptors::WaitThrough local_wait_on(const descriptors::OpenFile file, const short events, ::sockets::WaitFor &target)
{
	const auto &socket = socket_at(file);
	if (socket.stage == Stage::LISTENING) {
		target = {::sockets::Kind::LISTENER, static_cast<std::uint32_t>(socket.listener), ::sockets::READABLE, 0};
		return descriptors::WaitThrough::FS;
	}
	if (socket.stage == Stage::CONNECTED) {
		target = {::sockets::Kind::STREAM, static_cast<std::uint32_t>(socket.stream), wanted_of(events), 0};
		return descriptors::WaitThrough::FS;
	}
	return descriptors::WaitThrough::NOTHING;
}

} // namespace qos::posix::local_sockets::detail

namespace qos::posix::local_sockets {

constinit const descriptors::Operations OPERATIONS{
	.read = detail::local_read,
	.write = detail::local_write,
	.close = detail::local_close,
	.seek = nullptr,
	.status = detail::local_status,
	.access_mode = detail::local_access_mode,
	.readiness = detail::local_readiness,
	.is_terminal = nullptr,
	.wait_on = detail::local_wait_on,
};

bool is_local(const int fd)
{
	return descriptors::operations_of(fd) == &OPERATIONS;
}

int socket(const int type, const int protocol)
{
	const int kind = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (kind != SOCK_STREAM && kind != SOCK_SEQPACKET) {
		return descriptors::failed(kind == SOCK_DGRAM ? EPROTONOSUPPORT : EINVAL);	// streams and packets only
	}
	if (protocol != 0) {
		return descriptors::failed(EPROTONOSUPPORT);
	}
	const int fd = descriptors::allocate(OPERATIONS);
	if (fd < 0) {
		return fd;
	}
	const auto file = descriptors::open_file_of(fd);
	detail::socket_at(file) = {};
	detail::socket_at(file).is_packets = kind == SOCK_SEQPACKET;
	descriptors::set_nonblocking(file, (type & SOCK_NONBLOCK) != 0);
	return fd;
}

// A listener on a name of its own (the first free "\0socketpair N"), a
// stream to it and the stream accepted; the listener goes again
int socketpair(const int type, const int protocol, int fds[2])
{
	if (fds == nullptr) {
		return descriptors::failed(EFAULT);
	}
	const int kind = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
	if ((kind != SOCK_STREAM && kind != SOCK_SEQPACKET) || protocol != 0) {
		return descriptors::failed(kind == SOCK_STREAM || kind == SOCK_SEQPACKET || kind == SOCK_DGRAM ? EPROTONOSUPPORT : EINVAL);
	}
	::sockets::Listener listener{};
	std::string name;
	for (std::uint32_t number = 0;; ++number) {
		std::array<char, 16> digits{};
		const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), number).ptr;
		name.assign("\0socketpair ", 12);
		name.append(digits.data(), end);
		const auto result = fs::listen(name, listener);
		if (result == 0) {
			break;
		}
		if (result != detail::error_number(fs::SocketError::NAME_TAKEN)) {
			return descriptors::failed(ENOMEM);
		}
	}
	::sockets::Stream client{};
	fs::Accepted server{};
	const bool is_made = fs::open_socket(name, client) == 0;
	const bool is_accepted = is_made && fs::accept(listener, server) == 0;
	static_cast<void>(fs::close_listener(listener));
	if (!is_accepted) {
		if (is_made) {
			static_cast<void>(fs::close_socket(client));
		}
		return descriptors::failed(ENOMEM);
	}
	const int first = detail::adopt(client, ::sockets::Listener::NONE, type);
	if (first < 0) {
		static_cast<void>(fs::close_socket(server.stream));
		return -1;
	}
	const int second = detail::adopt(server.stream, ::sockets::Listener::NONE, type);
	if (second < 0) {
		static_cast<void>(::close(first));
		return -1;
	}
	detail::socket_at(descriptors::open_file_of(first)).is_packets = kind == SOCK_SEQPACKET;
	detail::socket_at(descriptors::open_file_of(second)).is_packets = kind == SOCK_SEQPACKET;
	fds[0] = first;
	fds[1] = second;
	return 0;
}

int bind(const int fd, const struct sockaddr *address, const socklen_t length)
{
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	auto name = detail::name_of(address, length);
	if (!name) {
		return descriptors::failed(name.error());
	}
	if (socket->stage != detail::Stage::CREATED) {
		return descriptors::failed(EINVAL);
	}
	const auto result = fs::listen(*name, socket->listener);
	if (result != 0) {
		socket->listener = ::sockets::Listener::NONE;
		return descriptors::failed(result == detail::error_number(fs::SocketError::NAME_TAKEN) ? EADDRINUSE : ENOMEM);
	}
	socket->name = std::move(*name);
	socket->is_name_own = true;
	socket->stage = detail::Stage::BOUND;
	return 0;
}

int connect(const int fd, const struct sockaddr *address, const socklen_t length)
{
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	auto name = detail::name_of(address, length);
	if (!name) {
		return descriptors::failed(name.error());
	}
	if (socket->stage == detail::Stage::CONNECTED) {
		return descriptors::failed(EISCONN);
	}
	if (socket->stage != detail::Stage::CREATED && socket->stage != detail::Stage::BOUND) {
		return descriptors::failed(EINVAL);
	}
	::sockets::Stream stream{};
	const auto result = fs::open_socket(*name, stream);
	if (result != 0) {
		const bool is_path = (*name)[0] != '\0';
		return descriptors::failed(result == detail::error_number(fs::SocketError::NO_LISTENER) ? (is_path ? ENOENT : ECONNREFUSED)
			: ENOMEM);
	}
	detail::close_handles(*socket);	// a name bound before: let go of
	socket->stream = stream;
	socket->name = std::move(*name);
	socket->is_name_own = false;
	socket->stage = detail::Stage::CONNECTED;
	return 0;
}

int listen(const int fd)
{
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (socket->stage == detail::Stage::LISTENING) {
		return 0;
	}
	if (socket->stage != detail::Stage::BOUND) {
		return descriptors::failed(EINVAL);	// no name to listen on (Linux would choose one)
	}
	socket->stage = detail::Stage::LISTENING;
	return 0;
}

int accept(const int fd, struct sockaddr *address, socklen_t *length, const int flags)
{
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (socket->stage != detail::Stage::LISTENING || (flags & ~(SOCK_NONBLOCK | SOCK_CLOEXEC)) != 0) {
		return descriptors::failed(EINVAL);
	}
	const bool is_nonblocking = descriptors::is_nonblocking(descriptors::open_file_of(fd));
	fs::Accepted accepted{};
	for (;;) {
		const auto result = fs::accept(socket->listener, accepted);
		if (result == 0) {
			break;
		}
		if (result != fs::NOT_YET) {
			return descriptors::failed(EINVAL);
		}
		if (is_nonblocking || !detail::wait_for(::sockets::Kind::LISTENER, static_cast<std::uint32_t>(socket->listener),
			::sockets::READABLE, socket->receive_timeout_ms)) {
			return descriptors::failed(EAGAIN);
		}
	}
	const bool is_packets = socket->is_packets;
	const int accepted_fd = detail::adopt(accepted.stream, ::sockets::Listener::NONE, flags);
	if (accepted_fd >= 0) {
		detail::socket_at(descriptors::open_file_of(accepted_fd)).is_packets = is_packets;
	}
	if (accepted_fd >= 0 && address != nullptr && length != nullptr) {
		const sockaddr_un unnamed{.sun_family = AF_UNIX, .sun_path = {}};	// the client has no name
		std::memcpy(address, &unnamed, std::min<std::size_t>(*length, sizeof(sa_family_t)));
		*length = sizeof(sa_family_t);
	}
	return accepted_fd;
}

ssize_t send(const int fd, const std::span<const std::byte> data, const int flags)
{
	return detail::send_passing(descriptors::open_file_of(fd), data, flags, {});
}

ssize_t receive(const int fd, const std::span<std::byte> into, const int flags)
{
	std::uint32_t count = 0;
	bool is_cut = false;
	return detail::receive_passing(descriptors::open_file_of(fd), into, flags, {}, count, is_cut);
}

// The buffers gathered into one; SCM_RIGHTS's descriptors passed with its
// first byte
ssize_t sendmsg(const int fd, const struct msghdr *message, const int flags)
{
	if (message == nullptr || message->msg_iovlen < 0 || (message->msg_iovlen > 0 && message->msg_iov == nullptr)) {
		return descriptors::failed(message == nullptr ? EFAULT : EINVAL);
	}
	std::vector<fs::Passed> passed;
	for (auto *header = CMSG_FIRSTHDR(message); header != nullptr; header = CMSG_NXTHDR(message, header)) {
		if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS || header->cmsg_len < CMSG_LEN(0)) {
			return descriptors::failed(EINVAL);
		}
		const auto count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
		for (std::size_t i = 0; i < count; ++i) {
			int passed_fd = 0;
			std::memcpy(&passed_fd, CMSG_DATA(header) + i * sizeof(int), sizeof(int));
			const auto thing = detail::passed_of(passed_fd);
			if (!thing) {
				return descriptors::failed(thing.error());
			}
			passed.push_back(*thing);
		}
	}
	std::vector<std::byte> data;
	for (int i = 0; i < message->msg_iovlen; ++i) {
		const auto *part = static_cast<const std::byte *>(message->msg_iov[i].iov_base);
		data.insert(data.end(), part, part + message->msg_iov[i].iov_len);
	}
	return detail::send_passing(descriptors::open_file_of(fd), data, flags, passed);
}

// Received into one buffer as long as the message's, then spread over its
// buffers; what came with the first byte as one SCM_RIGHTS, as many
// descriptors as the control buffer holds (the rest dropped: MSG_CTRUNC)
ssize_t recvmsg(const int fd, struct msghdr *message, const int flags)
{
	if (message == nullptr || message->msg_iovlen < 0 || (message->msg_iovlen > 0 && message->msg_iov == nullptr)) {
		return descriptors::failed(message == nullptr ? EFAULT : EINVAL);
	}
	std::size_t size = 0;
	for (int i = 0; i < message->msg_iovlen; ++i) {
		size += message->msg_iov[i].iov_len;
	}
	const std::size_t room = message->msg_control != nullptr && message->msg_controllen >= CMSG_LEN(0)
		? (message->msg_controllen - CMSG_LEN(0)) / sizeof(int) : 0;
	std::vector<std::byte> buffer(size);
	std::vector<fs::Passed> passed(room);
	std::uint32_t count = 0;
	bool is_cut = false;
	const auto received = detail::receive_passing(descriptors::open_file_of(fd), buffer, flags, passed, count, is_cut);
	if (received < 0) {
		return received;
	}
	std::size_t at = 0;
	for (int i = 0; i < message->msg_iovlen && at < static_cast<std::size_t>(received); ++i) {
		const auto part = std::min(message->msg_iov[i].iov_len, static_cast<std::size_t>(received) - at);
		std::memcpy(message->msg_iov[i].iov_base, buffer.data() + at, part);
		at += part;
	}
	message->msg_flags = (count > room ? MSG_CTRUNC : 0) | (is_cut ? MSG_TRUNC : 0);
	std::vector<int> fds;
	for (std::size_t i = 0; i < std::min<std::size_t>(count, room); ++i) {
		const int passed_fd = detail::descriptor_of(passed[i]);
		if (passed_fd >= 0) {
			fds.push_back(passed_fd);
		} else {
			message->msg_flags |= MSG_CTRUNC;
		}
	}
	if (fds.empty()) {
		message->msg_controllen = 0;
		return received;
	}
	auto *header = static_cast<cmsghdr *>(message->msg_control);
	header->cmsg_len = CMSG_LEN(fds.size() * sizeof(int));
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	std::memcpy(CMSG_DATA(header), fds.data(), fds.size() * sizeof(int));
	message->msg_controllen = std::min<std::size_t>(message->msg_controllen, CMSG_SPACE(fds.size() * sizeof(int)));
	return received;
}

int shutdown(const int fd, const int how)
{
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (how != SHUT_RD && how != SHUT_WR && how != SHUT_RDWR) {
		return descriptors::failed(EINVAL);
	}
	if (socket->stage != detail::Stage::CONNECTED && socket->stage != detail::Stage::ENDED) {
		return descriptors::failed(ENOTCONN);
	}
	if (how == SHUT_RDWR) {
		detail::close_handles(*socket);	// the other side sees the end
		socket->stage = detail::Stage::ENDED;
	} else if (how == SHUT_RD) {
		socket->is_read_shut = true;
	} else {
		socket->is_write_shut = true;	// no half close in fs: the end goes out at close
	}
	return 0;
}

int getsockname(const int fd, struct sockaddr *address, socklen_t *length)
{
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (address == nullptr || length == nullptr) {
		return descriptors::failed(EFAULT);
	}
	detail::fill(socket->is_name_own ? std::string_view{socket->name} : std::string_view{}, address, length);
	return 0;
}

int getpeername(const int fd, struct sockaddr *address, socklen_t *length)
{
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (socket->stage != detail::Stage::CONNECTED) {
		return descriptors::failed(ENOTCONN);
	}
	if (address == nullptr || length == nullptr) {
		return descriptors::failed(EFAULT);
	}
	detail::fill(socket->is_name_own ? std::string_view{} : std::string_view{socket->name}, address, length);
	return 0;
}

int setsockopt(const int fd, const int level, const int name, const void *value, const socklen_t length)
{
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (level != SOL_SOCKET) {
		return descriptors::failed(ENOPROTOOPT);
	}
	switch (name) {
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
	case SO_RCVBUF:
	case SO_SNDBUF:
	case SO_REUSEADDR:
	case SO_LINGER:
		return value != nullptr ? 0 : descriptors::failed(EFAULT);	// accepted, no effect: fs's rings are SOCKET_BUFFER
	default:
		return descriptors::failed(ENOPROTOOPT);
	}
}

int getsockopt(const int fd, const int level, const int name, void *value, socklen_t *length)
{
	auto *socket = detail::socket_of(fd);
	if (socket == nullptr) {
		return -1;
	}
	if (level != SOL_SOCKET) {
		return descriptors::failed(ENOPROTOOPT);
	}
	int number = 0;
	switch (name) {
	case SO_TYPE:
		number = socket->is_packets ? SOCK_SEQPACKET : SOCK_STREAM;
		break;
	case SO_ERROR:
		number = 0;
		break;
	case SO_ACCEPTCONN:
		number = socket->stage == detail::Stage::LISTENING ? 1 : 0;
		break;
	case SO_RCVBUF:
	case SO_SNDBUF:
		number = static_cast<int>(fs::SOCKET_BUFFER);
		break;
	case SO_RCVTIMEO:
	case SO_SNDTIMEO: {
		const auto ms = name == SO_RCVTIMEO ? socket->receive_timeout_ms : socket->send_timeout_ms;
		const timeval time{.tv_sec = static_cast<time_t>(ms / 1000), .tv_usec = static_cast<suseconds_t>(ms % 1000 * 1000)};
		return detail::give_option(&time, sizeof(time), value, length);
	}
	default:
		return descriptors::failed(ENOPROTOOPT);
	}
	return detail::give_option(&number, sizeof(number), value, length);
}

} // namespace qos::posix::local_sockets
