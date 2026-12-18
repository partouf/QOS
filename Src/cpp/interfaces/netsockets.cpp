// The caller's side of the module netsockets (qos/modules/netsockets.h): its
// exports return a number, these what it means, as a std::expected. Runs in
// the program that calls them (part of Output/libqosrt.a).
#include "qos/modules/netsockets.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netsockets {

std::expected<Received, ReceiveError> receive(const Socket socket, const std::span<std::byte> buffer,
	const std::uint32_t timeout_ms)
{
	Received received{};
	const auto result = netsockets::receive(socket, buffer,
		std::span<char>{reinterpret_cast<char *>(&received), sizeof(received)}, timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<ReceiveError>(result - 1));
	}
	return received;
}

std::expected<Listener, StreamError> listen(const ListenSetup &setup)
{
	auto listener = Listener::NONE;
	const auto result = netsockets::listen(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)},
		std::span<char>{reinterpret_cast<char *>(&listener), sizeof(listener)});
	if (result != 0) {
		return std::unexpected(static_cast<StreamError>(result - 1));
	}
	return listener;
}

std::expected<StreamInfo, StreamError> accept(const Listener listener, const std::uint32_t timeout_ms)
{
	StreamInfo info{};
	const auto result = netsockets::accept(listener, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)},
		timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<StreamError>(result - 1));
	}
	return info;
}

std::expected<StreamInfo, StreamError> connect(const ConnectSetup &setup)
{
	StreamInfo info{};
	const auto result = netsockets::connect(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)},
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
	if (result != 0) {
		return std::unexpected(static_cast<StreamError>(result - 1));
	}
	return info;
}

std::expected<std::uint32_t, StreamError> write(const Stream stream, const std::span<const std::byte> data,
	const std::uint32_t timeout_ms)
{
	TransferInfo info{};
	const auto result = netsockets::write(stream, data, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)},
		timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<StreamError>(result - 1));
	}
	return info.size;
}

std::expected<std::uint32_t, StreamError> read(const Stream stream, const std::span<std::byte> buffer,
	const std::uint32_t timeout_ms)
{
	TransferInfo info{};
	const auto result = netsockets::read(stream, buffer, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)},
		timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<StreamError>(result - 1));
	}
	return info.size;
}

} // namespace netsockets
