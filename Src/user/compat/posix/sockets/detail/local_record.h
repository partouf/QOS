// A local socket of the descriptor table, as local_sockets.cpp keeps it,
// by open file, and what its calls share (local_record.cpp)
#pragma once

#include "descriptors.h"
#include "qos/modules/fs.h"
#include "qos/modules/sockets.h"

#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace qos::posix::local_sockets::detail {

namespace descriptors = qos::posix::descriptors;

enum class Stage : std::uint8_t {
	CREATED,
	BOUND,		// the name is ours in fs (a listener), accept not yet
	LISTENING,
	CONNECTED,
	ENDED,		// shutdown(SHUT_RDWR): reads give 0, writes EPIPE
};

struct LocalSocket {
	Stage stage = Stage::CREATED;
	std::string name;		// bound to, or (connect) connected to
	bool is_name_own = false;	// name is getsockname's, else getpeername's
	::sockets::Listener listener = ::sockets::Listener::NONE;
	::sockets::Stream stream = ::sockets::Stream::NONE;
	std::uint32_t receive_timeout_ms = 0;	// 0: for good
	std::uint32_t send_timeout_ms = 0;
	bool is_read_shut = false;
	bool is_write_shut = false;
	bool is_packets = false;	// SOCK_SEQPACKET (accept gives its own to what it takes)
};

// fs::Passed::pages of a passed stream or listener that is SOCK_SEQPACKET
constexpr std::uint32_t PACKETS = 1;
// A message's length before its bytes
using PacketLength = std::uint32_t;

extern std::array<LocalSocket, descriptors::DESCRIPTOR_COUNT> sockets;	// by open file

constexpr std::size_t PATH_OFFSET = offsetof(sockaddr_un, sun_path);

LocalSocket &socket_at(const descriptors::OpenFile file);
LocalSocket *socket_of(const descriptors::OpenFile file);
LocalSocket *socket_of(const int fd);
std::expected<std::string, int> name_of(const sockaddr *address, const socklen_t length);
void fill(const std::string_view name, sockaddr *address, socklen_t *length);
std::uint32_t error_number(const fs::SocketError error);
bool is_nonblocking(const descriptors::OpenFile file, const int flags);
std::uint32_t ready(const ::sockets::Kind kind, const std::uint32_t handle, const std::uint32_t events, const std::uint32_t timeout_ms);
bool wait_for(const ::sockets::Kind kind, const std::uint32_t handle, const std::uint32_t events, const std::uint32_t limit_ms);
void close_handles(LocalSocket &socket);
int adopt(const ::sockets::Stream stream, const ::sockets::Listener listener, const int flags);
std::uint32_t milliseconds_of(const timeval &time);
int give_option(const void *value, const std::size_t size, void *into, socklen_t *length);

} // namespace qos::posix::local_sockets::detail
