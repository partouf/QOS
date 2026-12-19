#pragma once
// TCP stream sockets and listeners (tcp.cpp), owned by the program that
// opened them, as datagrams.h; their table is streams.h. netstack resets
// an ended program's streams itself too, in its next step.
#include "qos/modules/netsockets.h"
#include "qos/modules/netstack.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace netsockets::tcp {

void start();	// makes the table (in init: no global constructors in a module)

// netstack's reason, or NO_ROOM if the table of streams is full
std::expected<Listener, StreamError> listen(const ListenSetup &setup);
// A new stream of the caller's; its connection is reset if the table is full
std::expected<StreamInfo, StreamError> accept(Listener listener, std::uint32_t timeout_ms);
std::expected<StreamInfo, StreamError> connect(const ConnectSetup &setup);
// Bytes written or read
std::expected<std::uint32_t, StreamError> write(Stream stream, std::span<const std::byte> data, std::uint32_t timeout_ms);
std::expected<std::uint32_t, StreamError> read(Stream stream, std::span<std::byte> buffer, std::uint32_t timeout_ms);
bool close(Stream stream);
bool abort(Stream stream);
bool close(Listener listener);
// netstack's connection or listener behind the caller's stream or
// listener; nothing if it isn't one
std::optional<netstack::Connection> connection_of(Stream stream);
std::optional<netstack::Listener> listener_of(Listener listener);

// Every stream and listener of program reset or closed (it ended)
void close_all(std::uint32_t program);

} // namespace netsockets::tcp
