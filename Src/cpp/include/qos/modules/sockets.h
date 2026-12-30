#pragma once

// What the modules for sockets share (netstack, netsockets, fs's local
// sockets), and their callers: IPv4 addresses and endpoints, the handles,
// and what a wait asks for. Plain C++: it needs nothing from QOS. Exports
// may take these enums (qos/abi/module_api.h writes their namespace into
// the mangled name).
//
// A handle's number means something only to the module that gave it: a
// netstack connection and a netsockets stream are both Streams, but not
// the same numbers.

#include <cstdint>

namespace sockets {

struct Address {
	std::uint8_t octets[4];

	friend constexpr bool operator==(const Address &, const Address &) = default;
};

struct Endpoint {
	Address address;
	std::uint16_t port;
};
static_assert(sizeof(Endpoint) == 6);

constexpr std::uint32_t NO_HANDLE = 0xFFFFFFFF;

// Datagrams to and from one local port (UDP): netstack's binding,
// netsockets' socket
enum class Datagram : std::uint32_t {
	NONE = NO_HANDLE,
};

// A two-way byte stream: a TCP connection (netstack, netsockets), a local
// socket (fs)
enum class Stream : std::uint32_t {
	NONE = NO_HANDLE,
};

// Takes the streams that come to it: a TCP port, a local socket's name
enum class Listener : std::uint32_t {
	NONE = NO_HANDLE,
};

// Waiting for several at once (netstack::wait, netsockets::wait,
// fs::wait_sockets): each WaitFor names a handle and what for; the wait
// sets its ready to the events it has (all it asked for if the handle
// isn't valid: the next call on it says why)
enum class Kind : std::uint32_t {
	DATAGRAM = 0,
	STREAM = 1,
	LISTENER = 2,
	EVENTS = 3,	// not netstack: the caller's mailbox (its subscriptions' events), READABLE while one waits; no handle (0)
	// netsockets::wait only, which waits for what other modules have as well:
	LOCAL_STREAM = 4,	// fs's Stream
	LOCAL_LISTENER = 5,	// fs's Listener
	REMOTE_TERMINAL = 6,	// a channels::Terminal the caller made (open_remote): READABLE: output to take, WRITABLE: room to type
};

constexpr std::uint32_t READABLE = 1u << 0;	// something to receive, the end, or a stream to accept
constexpr std::uint32_t WRITABLE = 1u << 1;	// room to send (a datagram always), or the stream's end

struct WaitFor {
	Kind kind;
	std::uint32_t handle;	// the Datagram's, Stream's or Listener's number
	std::uint32_t events;	// READABLE, WRITABLE
	std::uint32_t ready;	// set by the wait
};
static_assert(sizeof(WaitFor) == 16);

constexpr std::uint32_t NO_TIME_LIMIT = 0xFFFFFFFF;	// a wait's timeout_ms: none
constexpr std::uint32_t NOT_WATCHED = 0xFFFFFFFF;	// the modules' watch functions: no memory

} // namespace sockets
