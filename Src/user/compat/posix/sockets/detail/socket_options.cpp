// Socket options' values (see socket_options.h)
#include "sockets/detail/socket_options.h"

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

int *number_option(Socket &socket, const int level, const int name)
{
	if (level != IPPROTO_TCP) {
		return nullptr;
	}
	switch (name) {
	case TCP_KEEPIDLE: return &socket.keep_idle_seconds;
	case TCP_KEEPINTVL: return &socket.keep_interval_seconds;
	case TCP_KEEPCNT: return &socket.keep_count;
	default: return nullptr;
	}
}

} // namespace qos::posix::sockets::detail
