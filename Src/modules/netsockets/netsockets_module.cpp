// The ring 0 module netsockets: UDP sockets and TCP stream sockets over
// the module netstack (interface: qos/modules/netsockets.h). This file is
// the exports: the callers' structs copied in and out, results encoded as
// the interface has them. The sockets are datagrams.h (UDP) and tcp.h
// (streams and listeners); every export first closes the sockets of
// programs that ended (ended.h).
#include "datagrams.h"
#include "ended.h"
#include "tcp.h"
#include "waiting.h"

#include "qos/memory.h"
#include "qos/modules/netsockets.h"
#include "qos/abi/module_api.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vector>

namespace netsockets::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	datagrams::start();
	tcp::start();
	return ended::start() ? 0 : 1;
}

// The caller's struct (its buffer need not be aligned); nothing if the
// buffer isn't one
template <typename Struct>
std::optional<Struct> given(const std::span<const char> in)
{
	if (in.size() != sizeof(Struct)) {
		return std::nullopt;
	}
	Struct result;
	memcpy(&result, in.data(), sizeof(result));
	return result;
}

template <typename Struct>
void put(const Struct &value, const std::span<char> out)
{
	memcpy(out.data(), &value, sizeof(value));
}

// An error as the exports return it: 0 is success
template <typename Error>
std::uint32_t failure(const Error error)
{
	return static_cast<std::uint32_t>(error) + 1;
}

// A result into out: 0, or the error's failure()
template <typename Value, typename Error>
std::uint32_t returned(const std::expected<Value, Error> &result, const std::span<char> out)
{
	if (!result) {
		return failure(result.error());
	}
	put(*result, out);
	return 0;
}

std::uint32_t returned(const std::expected<std::uint32_t, StreamError> &result, const std::span<char> out)
{
	return returned(result.transform([](const std::uint32_t size) { return TransferInfo{.size = size}; }), out);
}

} // namespace netsockets::detail

netsockets::Socket netsockets::open_client(const std::span<const char> setup)
{
	ended::close_sockets();
	const auto given = detail::given<ClientSetup>(setup);
	return given ? datagrams::open_client(*given) : Socket::NONE;
}

netsockets::Socket netsockets::open_server(const std::span<const char> setup)
{
	ended::close_sockets();
	const auto given = detail::given<ServerSetup>(setup);
	return given ? datagrams::open_server(*given) : Socket::NONE;
}

netsockets::SendResult netsockets::send(const Socket socket, const std::span<const std::byte> message)
{
	ended::close_sockets();
	return datagrams::send(socket, message);
}

netsockets::SendResult netsockets::send_to(const Socket socket, const std::span<const char> destination,
	const std::span<const std::byte> message)
{
	ended::close_sockets();
	const auto given = detail::given<Destination>(destination);
	return given ? datagrams::send_to(socket, *given, message) : SendResult::NO_SOCKET;
}

std::uint32_t netsockets::receive(const Socket socket, const std::span<std::byte> buffer, const std::span<char> received,
	const std::uint32_t timeout_ms)
{
	ended::close_sockets();
	if (received.size() != sizeof(Received)) {
		return detail::failure(ReceiveError::NO_SOCKET);
	}
	return detail::returned(datagrams::receive(socket, buffer, timeout_ms), received);
}

bool netsockets::close(const Socket socket)
{
	ended::close_sockets();
	return datagrams::close(socket);
}

std::uint32_t netsockets::listen(const std::span<const char> setup, const std::span<char> listener)
{
	ended::close_sockets();
	const auto given = detail::given<ListenSetup>(setup);
	if (!given || listener.size() != sizeof(Listener)) {
		return detail::failure(StreamError::BAD_ARGUMENTS);
	}
	return detail::returned(tcp::listen(*given), listener);
}

std::uint32_t netsockets::accept(const Listener listener, const std::span<char> info, const std::uint32_t timeout_ms)
{
	ended::close_sockets();
	if (info.size() != sizeof(StreamInfo)) {
		return detail::failure(StreamError::NO_SOCKET);
	}
	return detail::returned(tcp::accept(listener, timeout_ms), info);
}

std::uint32_t netsockets::connect(const std::span<const char> setup, const std::span<char> info)
{
	ended::close_sockets();
	const auto given = detail::given<ConnectSetup>(setup);
	if (!given || info.size() != sizeof(StreamInfo)) {
		return detail::failure(StreamError::BAD_ARGUMENTS);
	}
	return detail::returned(tcp::connect(*given), info);
}

std::uint32_t netsockets::write(const Stream stream, const std::span<const std::byte> data, const std::span<char> info,
	const std::uint32_t timeout_ms)
{
	ended::close_sockets();
	if (info.size() != sizeof(TransferInfo)) {
		return detail::failure(StreamError::NO_SOCKET);
	}
	return detail::returned(tcp::write(stream, data, timeout_ms), info);
}

std::uint32_t netsockets::read(const Stream stream, const std::span<std::byte> buffer, const std::span<char> info,
	const std::uint32_t timeout_ms)
{
	ended::close_sockets();
	if (info.size() != sizeof(TransferInfo)) {
		return detail::failure(StreamError::NO_SOCKET);
	}
	return detail::returned(tcp::read(stream, buffer, timeout_ms), info);
}

bool netsockets::close_stream(const Stream stream)
{
	ended::close_sockets();
	return tcp::close(stream);
}

bool netsockets::abort_stream(const Stream stream)
{
	ended::close_sockets();
	return tcp::abort(stream);
}

bool netsockets::close_listener(const Listener listener)
{
	ended::close_sockets();
	return tcp::close(listener);
}

std::uint32_t netsockets::wait(const std::span<char> things, const std::uint32_t timeout_ms)
{
	ended::close_sockets();
	if (things.size() % sizeof(::sockets::WaitFor) != 0) {
		return 0;
	}
	std::vector<::sockets::WaitFor> copy(things.size() / sizeof(::sockets::WaitFor));	// the caller's buffer need not be aligned
	memcpy(copy.data(), things.data(), things.size());
	const auto count = waiting::wait(copy, timeout_ms);
	memcpy(things.data(), copy.data(), things.size());
	return count;
}

namespace netsockets::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<Socket (*)(std::span<const char>)>(netsockets::open_client)>("open_client"),
	qos::module_api::export_function<static_cast<Socket (*)(std::span<const char>)>(netsockets::open_server)>("open_server"),
	qos::module_api::export_function<netsockets::send>("send"),
	qos::module_api::export_function<static_cast<SendResult (*)(Socket, std::span<const char>, std::span<const std::byte>)>(
		netsockets::send_to)>("send_to"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(Socket, std::span<std::byte>, std::span<char>, std::uint32_t)>(
		netsockets::receive)>("receive"),
	qos::module_api::export_function<netsockets::close>("close"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>, std::span<char>)>(
		netsockets::listen)>("listen"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(Listener, std::span<char>, std::uint32_t)>(
		netsockets::accept)>("accept"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>, std::span<char>)>(
		netsockets::connect)>("connect"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(Stream, std::span<const std::byte>, std::span<char>,
		std::uint32_t)>(netsockets::write)>("write"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(Stream, std::span<std::byte>, std::span<char>,
		std::uint32_t)>(netsockets::read)>("read"),
	qos::module_api::export_function<netsockets::close_stream>("close_stream"),
	qos::module_api::export_function<netsockets::abort_stream>("abort_stream"),
	qos::module_api::export_function<netsockets::close_listener>("close_listener"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<char>, std::uint32_t)>(netsockets::wait)>("wait"),
};

} // namespace netsockets::detail

QOS_MODULE("netsockets", netsockets::detail::EXPORTS, netsockets::detail::init);
