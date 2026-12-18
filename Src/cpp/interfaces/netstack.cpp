// The caller's side of the module netstack (qos/modules/netstack.h): its
// exports return a number, these what it means, as a std::expected. Part of
// the modules that call them (tools/build_lib.sh).
#include "qos/modules/netstack.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netstack {

std::expected<Listener, TcpError> tcp_listen(const ListenSetup &setup)
{
	auto listener = Listener::NONE;
	const auto result = netstack::tcp_listen(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)},
		std::span<char>{reinterpret_cast<char *>(&listener), sizeof(listener)});
	if (result != 0) {
		return std::unexpected(static_cast<TcpError>(result - 1));
	}
	return listener;
}

std::expected<ConnectionInfo, TcpError> tcp_accept(const Listener listener, const std::uint32_t timeout_ms)
{
	ConnectionInfo info{};
	const auto result = netstack::tcp_accept(listener, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)},
		timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<TcpError>(result - 1));
	}
	return info;
}

std::expected<ConnectionInfo, TcpError> tcp_connect(const ConnectSetup &setup)
{
	ConnectionInfo info{};
	const auto result = netstack::tcp_connect(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)},
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
	if (result != 0) {
		return std::unexpected(static_cast<TcpError>(result - 1));
	}
	return info;
}

std::expected<std::uint32_t, TcpError> tcp_send(const Connection connection, const std::span<const std::byte> data,
	const std::uint32_t timeout_ms)
{
	TransferInfo info{};
	const auto result = netstack::tcp_send(connection, data, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)},
		timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<TcpError>(result - 1));
	}
	return info.size;
}

std::expected<std::uint32_t, TcpError> tcp_receive(const Connection connection, const std::span<std::byte> buffer,
	const std::uint32_t timeout_ms)
{
	TransferInfo info{};
	const auto result = netstack::tcp_receive(connection, buffer, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)},
		timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<TcpError>(result - 1));
	}
	return info.size;
}

} // namespace netstack
