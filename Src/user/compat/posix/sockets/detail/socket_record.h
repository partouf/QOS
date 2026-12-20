// A socket of the descriptor table, as sockets.cpp keeps it, by open file
// (socket_record.cpp)
#pragma once

#include "descriptors.h"
#include "per_file.h"
#include "qos/modules/netsockets.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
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
	// TCP_KEEPIDLE, TCP_KEEPINTVL, TCP_KEEPCNT (Linux's defaults): kept, as
	// keep_alive, not used: netstack sends no keep-alive probes
	int keep_idle_seconds = 7200;
	int keep_interval_seconds = 75;
	int keep_count = 9;
	int receive_buffer = DEFAULT_BUFFER_SIZE;
	int send_buffer = DEFAULT_BUFFER_SIZE;
	// taken in ahead of the call that wants it (a readiness test, MSG_PEEK)
	std::vector<std::byte> pending;		// stream bytes from pending_offset, or one datagram
	std::size_t pending_offset = 0;
	bool has_pending_datagram = false;
	netsockets::Received pending_received{};
	std::optional<netsockets::StreamInfo> pending_accept;
};

extern PerFile<Socket> sockets;	// by open file

extern const descriptors::Operations OPERATIONS;

Socket *socket_of(const descriptors::OpenFile file);
Socket *socket_of(const int fd);
std::size_t pending_bytes(const Socket &socket);
void close_handles(Socket &socket);

} // namespace qos::posix::sockets::detail
