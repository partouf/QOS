#pragma once
// TCP for netstack's callers (connections.cpp): listeners and connections
// in the TCP table (tcp_table.h), the stack stepped while waiting for a
// connection, room to send or data to read
#include "qos/modules/netstack.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netstack::connections {

// NO_INTERFACE: the address isn't this host's; else TcpTable::listen's
std::expected<Listener, TcpError> listen(const ListenSetup &setup);
bool unlisten(Listener listener);
std::expected<ConnectionInfo, TcpError> accept(Listener listener, std::uint32_t timeout_ms);
// Waits until the connection is open or closed again
std::expected<ConnectionInfo, TcpError> connect(const ConnectSetup &setup);
// Bytes taken or read; 0 read: the peer closed and everything was read
std::expected<std::uint32_t, TcpError> send(Connection connection, std::span<const std::byte> data, std::uint32_t timeout_ms);
std::expected<std::uint32_t, TcpError> receive(Connection connection, std::span<std::byte> buffer, std::uint32_t timeout_ms);
bool close(Connection connection);
bool abort(Connection connection);

// TCP's numbers in effect (etc/tcp.conf)
TcpSettingsInfo settings();

} // namespace netstack::connections
