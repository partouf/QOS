// A local socket of the descriptor table (see local_record.h)
#include "sockets/detail/local_record.h"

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

namespace qos::posix::local_sockets::detail {

namespace descriptors = qos::posix::descriptors;

std::array<LocalSocket, descriptors::DESCRIPTOR_COUNT> sockets;

LocalSocket &socket_at(const descriptors::OpenFile file)
{
	return sockets[descriptors::index_of(file)];
}

// The open file's local socket, nullptr if it isn't one (errno EBADF or
// ENOTSOCK)
LocalSocket *socket_of(const descriptors::OpenFile file)
{
	const auto *operations = descriptors::operations_of(file);
	if (operations != &OPERATIONS) {
		descriptors::failed(operations == nullptr ? EBADF : ENOTSOCK);
		return nullptr;
	}
	return &socket_at(file);
}

LocalSocket *socket_of(const int fd)
{
	return socket_of(descriptors::open_file_of(fd));
}

// The name in fs a sockaddr_un names: a path up to its '\0', or an
// abstract name (a leading '\0') with all its bytes
std::expected<std::string, int> name_of(const sockaddr *address, const socklen_t length)
{
	if (address == nullptr) {
		return std::unexpected{EFAULT};
	}
	if (length <= PATH_OFFSET || length > sizeof(sockaddr_un) || address->sa_family != AF_UNIX) {
		return std::unexpected{EINVAL};
	}
	const auto *path = reinterpret_cast<const char *>(address) + PATH_OFFSET;
	const auto size = length - PATH_OFFSET;
	const std::string_view text = path[0] == '\0' ? std::string_view{path, size} : std::string_view{path, strnlen(path, size)};
	if (text.empty() || text == std::string_view{"\0", 1}) {
		return std::unexpected{EINVAL};
	}
	return std::string{text};
}

// name as a sockaddr_un into the caller's buffer, cut to *length (*length
// then the whole size)
void fill(const std::string_view name, sockaddr *address, socklen_t *length)
{
	sockaddr_un whole{};
	whole.sun_family = AF_UNIX;
	const auto size = std::min(name.size(), sizeof(whole.sun_path));
	std::memcpy(whole.sun_path, name.data(), size);
	const bool is_path = !name.empty() && name[0] != '\0';
	const auto full = static_cast<socklen_t>(PATH_OFFSET + size + (is_path && size < sizeof(whole.sun_path) ? 1 : 0));
	std::memcpy(address, &whole, std::min(*length, full));
	*length = full;
}

std::uint32_t error_number(const fs::SocketError error)
{
	return static_cast<std::uint32_t>(error) + 1;
}

bool is_nonblocking(const descriptors::OpenFile file, const int flags)
{
	return (flags & MSG_DONTWAIT) != 0 || descriptors::is_nonblocking(file);
}

// What fs says of one stream or listener now (events: ::sockets'), waiting
// up to timeout_ms (0: only a look)
std::uint32_t ready(const ::sockets::Kind kind, const std::uint32_t handle, const std::uint32_t events, const std::uint32_t timeout_ms)
{
	::sockets::WaitFor thing{kind, handle, events, 0};
	return fs::wait_sockets(std::span{&thing, 1}, timeout_ms) != 0 ? thing.ready : 0;
}

// A wait for a blocking call: false if its time limit (0: none) ran out
bool wait_for(const ::sockets::Kind kind, const std::uint32_t handle, const std::uint32_t events, const std::uint32_t limit_ms)
{
	return ready(kind, handle, events, limit_ms == 0 ? ::sockets::NO_TIME_LIMIT : limit_ms) != 0;
}

void close_handles(LocalSocket &socket)
{
	if (socket.stream != ::sockets::Stream::NONE) {
		static_cast<void>(fs::close_socket(socket.stream));
		socket.stream = ::sockets::Stream::NONE;
	}
	if (socket.listener != ::sockets::Listener::NONE) {
		static_cast<void>(fs::close_listener(socket.listener));
		socket.listener = ::sockets::Listener::NONE;
	}
}

// A new descriptor for a stream or listener that is already the program's
// (accepted, received, socketpair); -1 (errno) if there is no number, the
// handle closed then
int adopt(const ::sockets::Stream stream, const ::sockets::Listener listener, const int flags)
{
	const int fd = descriptors::allocate(OPERATIONS);
	if (fd < 0) {
		if (stream != ::sockets::Stream::NONE) {
			static_cast<void>(fs::close_socket(stream));
		}
		if (listener != ::sockets::Listener::NONE) {
			static_cast<void>(fs::close_listener(listener));
		}
		return fd;
	}
	const auto file = descriptors::open_file_of(fd);
	auto &socket = socket_at(file);
	socket = {};
	socket.stage = stream != ::sockets::Stream::NONE ? Stage::CONNECTED : Stage::LISTENING;
	socket.stream = stream;
	socket.listener = listener;
	descriptors::set_nonblocking(file, (flags & SOCK_NONBLOCK) != 0);
	return fd;
}

std::uint32_t milliseconds_of(const timeval &time)
{
	if (time.tv_sec < 0 || time.tv_usec < 0) {
		return 0;
	}
	const auto ms = static_cast<std::uint64_t>(time.tv_sec) * 1000 + static_cast<std::uint64_t>(time.tv_usec + 999) / 1000;
	return static_cast<std::uint32_t>(std::min<std::uint64_t>(ms, ::sockets::NO_TIME_LIMIT - 1));
}

int give_option(const void *value, const std::size_t size, void *into, socklen_t *length)
{
	if (into == nullptr || length == nullptr) {
		return descriptors::failed(EFAULT);
	}
	std::memcpy(into, value, std::min<std::size_t>(*length, size));
	*length = static_cast<socklen_t>(std::min<std::size_t>(*length, size));
	return 0;
}

} // namespace qos::posix::local_sockets::detail
