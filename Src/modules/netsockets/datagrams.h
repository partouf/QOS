#pragma once
// UDP sockets (datagrams.cpp): a socket is a netstack binding (a local
// address or any, and a port; a client's also names its remote endpoint,
// so it only receives from there) owned by the program that opened it
// (programs::current(); programs::NONE for a module): only it can use or
// close it. Their table is sockets.h.
#include "qos/modules/netsockets.h"
#include "qos/modules/netstack.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace netsockets::datagrams {

void start();	// makes the table (in init: no global constructors in a module)

// The caller's new socket; Socket::NONE if netstack or the table refuses
Socket open_client(const ClientSetup &setup);
Socket open_server(const ServerSetup &setup);	// port 0 is refused: a server listens on a known port
// A client's message to its remote endpoint, a server's to destination
SendResult send(Socket socket, std::span<const std::byte> message);
SendResult send_to(Socket socket, const Destination &destination, std::span<const std::byte> message);
std::expected<Received, ReceiveError> receive(Socket socket, std::span<std::byte> buffer, std::uint32_t timeout_ms);
bool close(Socket socket);
// netstack's binding behind the caller's socket; nothing if it isn't one
std::optional<netstack::Binding> binding_of(Socket socket);

// Every socket of program closed (it ended)
void close_all(std::uint32_t program);

} // namespace netsockets::datagrams
