#pragma once

// The interface of the module netsockets (Src/modules/netsockets/): UDP
// sockets over the module netstack, each bound to one local address of
// this host or to any (0.0.0.0: every address of every interface) and a
// port. A client socket talks to one remote endpoint: it sends there (from
// the interface the route takes) and only receives from there. A server
// socket listens on its port: it receives from anyone and answers with
// send_to. Plain C++: it needs nothing from QOS.
// Open to programs: a program's sockets are its own, and are closed when
// it ends.
//
// Stream sockets (TCP, over netstack's connections; below the datagram
// part): a listener on a local endpoint accepts streams; connect opens one
// to a remote endpoint; write and read move bytes (read gives 0 at the
// end of the stream); close_stream closes in order, close_listener stops
// listening. Waiting calls do the stack's work meanwhile.
//
//   const auto socket = netsockets::open_client({.remote = {.address = {10, 0, 2, 2}, .port = 5555}});
//   netsockets::send(socket, message);		// std::span<const std::byte>
//   const auto reply = netsockets::receive(socket, buffer, 1000);	// up to a second
//   if (reply) { ... reply->size bytes from reply->source ... }
//   netsockets::close(socket);

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace netsockets {

enum class Socket : std::uint32_t {
	NONE = 0xFFFFFFFF,
};

struct Address {
	std::uint8_t octets[4];
};

struct Endpoint {
	Address address;
	std::uint16_t port;
};
static_assert(sizeof(Endpoint) == 6);

struct ClientSetup {
	Endpoint remote;	// where messages go, and the only sender received from
	Endpoint local;		// where they come from: address 0.0.0.0 any, port 0 a free one (49152 and up)
};
static_assert(sizeof(ClientSetup) == 12);

struct ServerSetup {
	Endpoint local;		// where it listens: address 0.0.0.0 every address; the port isn't 0
};
static_assert(sizeof(ServerSetup) == 6);

enum class SendResult : std::uint32_t {
	SENT,
	NO_INTERFACE,		// no interface has the socket's address, or there is none (etc/network.conf)
	NO_ROUTE,
	NO_NEIGHBOUR,		// the next hop didn't answer ARP in time
	TOO_BIG,		// more than MAX_MESSAGE
	DEVICE_REFUSED,
	NO_SOCKET,		// not an open socket of the caller's (or send on a server socket: send_to)
};

// A received message: size bytes of it in the buffer, from source, sent to
// local (one of this host's addresses, or a broadcast address)
struct Received {
	std::uint32_t size;
	Endpoint source;
	Address local;		// a server on every address answers from here (send_to's from)
	bool truncated;		// it was bigger than the buffer: the rest is lost
	std::uint8_t reserved;
};
static_assert(sizeof(Received) == 16);

enum class ReceiveError : std::uint32_t {
	TIMED_OUT,
	NO_SOCKET,
};

constexpr std::uint32_t MAX_MESSAGE = 1500 - 20 - 8;

// netsockets::open_client(setup) -> a new client socket (Socket::NONE:
// none: the local address isn't this host's, the local port taken, no free
// socket). Call the overload below.
[[nodiscard]] Socket open_client(std::span<const char> setup);

[[nodiscard]] inline Socket open_client(const ClientSetup &setup)
{
	return netsockets::open_client(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)});
}

// netsockets::open_server(setup) -> a new server socket (Socket::NONE as
// above, or port 0). Call the overload below.
[[nodiscard]] Socket open_server(std::span<const char> setup);

[[nodiscard]] inline Socket open_server(const ServerSetup &setup)
{
	return netsockets::open_server(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)});
}

// netsockets::send(socket, message) -> the message as one datagram to a
// client socket's remote endpoint
[[nodiscard]] SendResult send(Socket socket, std::span<const std::byte> message);

// Where send_to sends: to an endpoint, from one of this host's addresses
// (0.0.0.0: the socket's, or for a socket on every address the one the
// route takes; answering, Received::local)
struct Destination {
	Endpoint to;
	Address from;
};
static_assert(sizeof(Destination) == 10);

// netsockets::send_to(socket, destination, message) -> the message as one
// datagram from a server socket to destination (exactly
// sizeof(Destination) bytes; NO_SOCKET also for a from address that isn't
// the socket's or this host's). Call the overload below.
[[nodiscard]] SendResult send_to(Socket socket, std::span<const char> destination, std::span<const std::byte> message);

[[nodiscard]] inline SendResult send_to(const Socket socket, const Destination &destination, const std::span<const std::byte> message)
{
	return netsockets::send_to(socket, std::span<const char>{reinterpret_cast<const char *>(&destination), sizeof(destination)},
		message);
}

// netsockets::receive(socket, buffer, received, timeout_ms) -> 0 if a
// message was copied into buffer (received: exactly sizeof(Received) bytes
// says how much and from where), else a ReceiveError + 1. Waits up to
// timeout_ms (0: only what is there). Call the overload below.
[[nodiscard]] std::uint32_t receive(Socket socket, std::span<std::byte> buffer, std::span<char> received, std::uint32_t timeout_ms);

[[nodiscard]] std::expected<Received, ReceiveError> receive(Socket socket, std::span<std::byte> buffer, std::uint32_t timeout_ms);

// netsockets::close(socket) -> whether it was an open socket of the
// caller's (now closed; what it had received is dropped)
bool close(Socket socket);

// Stream sockets (TCP)

enum class Stream : std::uint32_t {
	NONE = 0xFFFFFFFF,
};

enum class Listener : std::uint32_t {
	NONE = 0xFFFFFFFF,
};

enum class StreamError : std::uint32_t {
	TIMED_OUT,		// the wait ran out (nothing happened yet: try again)
	NO_SOCKET,		// not an open stream or listener of the caller's
	RESET,			// the peer reset the stream
	REFUSED,		// connect: nobody listens there
	GAVE_UP,		// the peer stopped answering
	ABORTED,		// this side reset it (closed with unread data, ...)
	NO_INTERFACE,		// the local address is on no interface, or there is none
	NO_ROUTE,
	NO_NEIGHBOUR,		// the next hop didn't answer ARP
	ADDRESS_IN_USE,		// the local port is taken
	NO_ROOM,		// no free stream, listener or port
	BAD_ARGUMENTS,
};

struct ListenSetup {
	Endpoint local;		// address 0.0.0.0: every address of this host; the port isn't 0
	std::uint16_t backlog;	// handshakes kept until accepted; 0: etc/tcp.conf's default_backlog
};
static_assert(sizeof(ListenSetup) == 8);

struct ConnectSetup {
	Endpoint remote;
	Endpoint local;			// address 0.0.0.0: the route's; port 0: a free one
	std::uint32_t timeout_ms;	// for the handshake; 0: etc/tcp.conf's connect_timeout
};
static_assert(sizeof(ConnectSetup) == 16);

struct StreamInfo {
	Stream stream;
	Endpoint local;
	Endpoint remote;
};
static_assert(sizeof(StreamInfo) == 16);

struct TransferInfo {
	std::uint32_t size;	// bytes written or read (read: 0 is the end of the stream)
};

// netsockets::listen(setup, listener) -> 0 with a new listener in listener
// (exactly sizeof(Listener) bytes), else a StreamError + 1 (NO_INTERFACE:
// the address isn't this host's; ADDRESS_IN_USE: the port is taken;
// NO_ROOM; BAD_ARGUMENTS: port 0, ...). Call the overload below.
[[nodiscard]] std::uint32_t listen(std::span<const char> setup, std::span<char> listener);

[[nodiscard]] std::expected<Listener, StreamError> listen(const ListenSetup &setup);

// netsockets::accept(listener, info, timeout_ms) -> 0 with a new stream in
// info (exactly sizeof(StreamInfo) bytes: the stream, where it came to and
// from), else a StreamError + 1. Waits up to timeout_ms (0: only what is
// there). Call the overload below.
[[nodiscard]] std::uint32_t accept(Listener listener, std::span<char> info, std::uint32_t timeout_ms);

[[nodiscard]] std::expected<StreamInfo, StreamError> accept(Listener listener, std::uint32_t timeout_ms);

// netsockets::connect(setup, info) -> 0 with the new stream in info once
// it is connected, else a StreamError + 1. Call the overload below.
[[nodiscard]] std::uint32_t connect(std::span<const char> setup, std::span<char> info);

[[nodiscard]] std::expected<StreamInfo, StreamError> connect(const ConnectSetup &setup);

// netsockets::write(stream, data, info, timeout_ms) -> 0 when some of data
// was taken (info.size bytes, as much as there was room for: write the rest
// again), else a StreamError + 1 (TIMED_OUT: no room within timeout_ms).
// Call the overload below.
[[nodiscard]] std::uint32_t write(Stream stream, std::span<const std::byte> data, std::span<char> info, std::uint32_t timeout_ms);

std::expected<std::uint32_t, StreamError> write(Stream stream, std::span<const std::byte> data, std::uint32_t timeout_ms);

// netsockets::read(stream, buffer, info, timeout_ms) -> 0 with info.size
// bytes read into buffer (0: the end of the stream), else a StreamError +
// 1 (TIMED_OUT: nothing within timeout_ms). Call the overload below.
[[nodiscard]] std::uint32_t read(Stream stream, std::span<std::byte> buffer, std::span<char> info, std::uint32_t timeout_ms);

std::expected<std::uint32_t, StreamError> read(Stream stream, std::span<std::byte> buffer, std::uint32_t timeout_ms);

// netsockets::close_stream(stream) -> whether it was an open stream of the
// caller's: what was written still goes, then it closes (with unread data:
// a reset). netsockets::abort_stream(stream): the same with a reset at
// once. netsockets::close_listener(listener) -> whether it was one (the
// streams it had not handed out yet are reset).
bool close_stream(Stream stream);
bool abort_stream(Stream stream);
bool close_listener(Listener listener);

// Waiting for several at once (a program's poll): each WaitFor names one of
// the caller's sockets, streams or listeners and what for; wait() sets its
// ready to the events it has (all it asked for if it isn't the caller's
// any more: the next call on it says why).
enum class WaitKind : std::uint32_t {
	SOCKET = 0,
	STREAM = 1,
	LISTENER = 2,
};

constexpr std::uint32_t WAIT_READABLE = 1u << 0;	// a datagram, data or the stream's end; a stream to accept
constexpr std::uint32_t WAIT_WRITABLE = 1u << 1;	// room to write (a socket always), or the stream's end

struct WaitFor {
	WaitKind kind;
	std::uint32_t handle;	// the Socket's, Stream's or Listener's number
	std::uint32_t events;	// WAIT_READABLE, WAIT_WRITABLE
	std::uint32_t ready;	// set by wait()
};
static_assert(sizeof(WaitFor) == 16);

// netsockets::wait(things, timeout_ms) -> how many of things are ready
// (their ready set), 0 if timeout_ms passed first (0: only a look). The
// caller waits without using its core: it is woken when one of them
// changes (a shared core runs the others meanwhile). Call the overload
// below.
[[nodiscard]] std::uint32_t wait(std::span<char> things, std::uint32_t timeout_ms);

[[nodiscard]] inline std::uint32_t wait(const std::span<WaitFor> things, const std::uint32_t timeout_ms)
{
	return netsockets::wait(std::span<char>{reinterpret_cast<char *>(things.data()), things.size_bytes()}, timeout_ms);
}

} // namespace netsockets
