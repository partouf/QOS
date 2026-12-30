// The ring 0 module netstack: IPv4, UDP and TCP over the network devices of
// the module netdev (interface: qos/modules/netstack.h). This file is only the
// exports: it copies the callers' structs in and out and calls the
// layers, each in files of its own (each file's header says what it holds).
#include "calls/bindings.h"
#include "calls/connections.h"
#include "calls/conversions.h"
#include "calls/ping.h"
#include "calls/readiness.h"
#include "calls/waiters.h"
#include "link/loopback.h"
#include "polling.h"
#include "stack.h"

#include "qos/memory.h"
#include "qos/modules/netstack.h"
#include "qos/modules/programs.h"
#include "qos/abi/module_api.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace netstack::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	static_cast<void>(loopback::add(stack::want_step));	// without it, only 127.0.0.1 is missing (and its line in the boot says so)
	stack::start();
	return 0;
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

// A struct into the caller's buffer; false (nothing copied) if it isn't one
template <typename Struct>
bool put(const std::optional<Struct> &value, const std::span<char> out)
{
	if (!value || out.size() != sizeof(Struct)) {
		return false;
	}
	memcpy(out.data(), &*value, sizeof(Struct));
	return true;
}

// A TCP error as the exports return it: 0 is success
std::uint32_t failure(const TcpError error)
{
	return static_cast<std::uint32_t>(error) + 1;
}

// A TCP result as the exports return it: 0 and the value in out, or the
// error's failure()
template <typename Value>
std::uint32_t returned(const std::expected<Value, TcpError> &result, const std::span<char> out)
{
	if (!result) {
		return failure(result.error());
	}
	if constexpr (std::is_same_v<Value, std::uint32_t>) {
		static_cast<void>(put(std::optional{TransferInfo{.size = *result}}, out));	// the size was checked
	} else {
		static_cast<void>(put(std::optional{*result}, out));
	}
	return 0;
}

} // namespace netstack::detail

bool netstack::interface(const std::string_view driver, const std::uint32_t number, const std::span<char> out)
{
	return detail::put(stack::interface_info(driver, number), out);
}

bool netstack::address(const std::string_view driver, const std::uint32_t number, const std::uint32_t index,
	const std::span<char> out)
{
	return detail::put(stack::address_info(driver, number, index), out);
}

bool netstack::read_settings()
{
	return stack::read_settings();
}

bool netstack::frames(const std::string_view driver, const std::uint32_t number, const std::span<char> out)
{
	return detail::put(stack::frame_counts(driver, number), out);
}

netstack::PingResult netstack::ping(const std::span<const char> address, const std::uint32_t timeout_ms)
{
	const auto given = detail::given<Address>(address);
	return given ? pings::ping(conversions::to_ipv4(*given), timeout_ms) : PingResult::BAD_ARGUMENTS;
}

netstack::Binding netstack::bind(const std::span<const char> setup)
{
	const auto given = detail::given<BindSetup>(setup);
	return given ? bindings::bind(*given) : Binding::NONE;
}

std::uint16_t netstack::local_port(const Binding binding)
{
	return bindings::local_port(binding);
}

bool netstack::unbind(const Binding binding)
{
	return bindings::unbind(binding);
}

netstack::SendResult netstack::send_udp(const Binding binding, const std::span<const char> destination,
	const std::span<const std::byte> payload)
{
	const auto given = detail::given<Destination>(destination);
	return given ? bindings::send(binding, *given, payload) : SendResult::BAD_ARGUMENTS;
}

netstack::ReceiveResult netstack::receive_udp(const Binding binding, const std::span<std::byte> buffer,
	const std::span<char> info, const std::uint32_t timeout_ms)
{
	if (info.size() != sizeof(ReceivedInfo)) {
		return ReceiveResult::BAD_ARGUMENTS;
	}
	const auto received = bindings::receive(binding, buffer, timeout_ms);
	if (!received) {
		return received.error();
	}
	static_cast<void>(detail::put(std::optional{*received}, info));	// the size was checked
	return ReceiveResult::RECEIVED;
}

std::uint32_t netstack::tcp_listen(const std::span<const char> setup, const std::span<char> listener)
{
	const auto given = detail::given<ListenSetup>(setup);
	if (!given || listener.size() != sizeof(Listener)) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	return detail::returned(connections::listen(*given), listener);
}

bool netstack::tcp_unlisten(const Listener listener)
{
	return connections::unlisten(listener);
}

std::uint32_t netstack::tcp_accept(const Listener listener, const std::span<char> info, const std::uint32_t timeout_ms)
{
	if (info.size() != sizeof(ConnectionInfo)) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	return detail::returned(connections::accept(listener, timeout_ms), info);
}

std::uint32_t netstack::tcp_connect(const std::span<const char> setup, const std::span<char> info)
{
	const auto given = detail::given<ConnectSetup>(setup);
	if (!given || info.size() != sizeof(ConnectionInfo)) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	return detail::returned(connections::connect(*given), info);
}

std::uint32_t netstack::tcp_send(const Connection connection, const std::span<const std::byte> data,
	const std::span<char> info, const std::uint32_t timeout_ms)
{
	if (info.size() != sizeof(TransferInfo)) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	return detail::returned(connections::send(connection, data, timeout_ms), info);
}

std::uint32_t netstack::tcp_receive(const Connection connection, const std::span<std::byte> buffer,
	const std::span<char> info, const std::uint32_t timeout_ms)
{
	if (info.size() != sizeof(TransferInfo)) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	return detail::returned(connections::receive(connection, buffer, timeout_ms), info);
}

bool netstack::tcp_close(const Connection connection)
{
	return connections::close(connection);
}

bool netstack::tcp_abort(const Connection connection)
{
	return connections::abort(connection);
}

bool netstack::tcp_settings(const std::span<char> out)
{
	return detail::put(std::optional{connections::settings()}, out);
}

std::uint32_t netstack::wait(const std::span<char> things, const std::uint32_t timeout_ms)
{
	if (things.size() % sizeof(sockets::WaitFor) != 0) {
		return 0;
	}
	std::vector<sockets::WaitFor> copy(things.size() / sizeof(sockets::WaitFor));	// the caller's buffer need not be aligned
	memcpy(copy.data(), things.data(), things.size());
	const auto count = readiness::wait(copy, timeout_ms);
	memcpy(things.data(), copy.data(), things.size());
	return count;
}

std::uint32_t netstack::watch(const std::span<const char> things)
{
	std::vector<sockets::WaitFor> copy(things.size() / sizeof(sockets::WaitFor));
	memcpy(copy.data(), things.data(), copy.size() * sizeof(sockets::WaitFor));
	return readiness::watch(copy);
}

void netstack::unwatch()
{
	waiters::forget();
}

std::uint32_t netstack::longest_rest(const std::uint32_t start)
{
	return waiters::must_poll() ? polling::rest_length(start) : 0;
}

namespace netstack::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<char>)>(
		netstack::interface)>("interface"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::uint32_t, std::span<char>)>(
		netstack::address)>("address"),
	qos::module_api::export_function<netstack::read_settings>("read_settings",
		qos::module_api::up_to_clearance(programs::CLEARANCE_PRIVILEGED_USERS)),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<char>)>(
		netstack::frames)>("frames"),
	qos::module_api::export_function<static_cast<PingResult (*)(std::span<const char>, std::uint32_t)>(netstack::ping)>("ping"),
	qos::module_api::export_function<static_cast<Binding (*)(std::span<const char>)>(netstack::bind)>("bind",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<netstack::local_port>("local_port", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<netstack::unbind>("unbind", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<SendResult (*)(Binding, std::span<const char>, std::span<const std::byte>)>(
		netstack::send_udp)>("send_udp", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<ReceiveResult (*)(Binding, std::span<std::byte>, std::span<char>, std::uint32_t)>(
		netstack::receive_udp)>("receive_udp", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>, std::span<char>)>(
		netstack::tcp_listen)>("tcp_listen"),
	qos::module_api::export_function<netstack::tcp_unlisten>("tcp_unlisten", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(Listener, std::span<char>, std::uint32_t)>(
		netstack::tcp_accept)>("tcp_accept", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>, std::span<char>)>(
		netstack::tcp_connect)>("tcp_connect", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(Connection, std::span<const std::byte>, std::span<char>,
		std::uint32_t)>(netstack::tcp_send)>("tcp_send", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(Connection, std::span<std::byte>, std::span<char>,
		std::uint32_t)>(netstack::tcp_receive)>("tcp_receive", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<netstack::tcp_close>("tcp_close", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<netstack::tcp_abort>("tcp_abort", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::span<char>)>(netstack::tcp_settings)>("tcp_settings"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<char>, std::uint32_t)>(netstack::wait)>("wait",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<netstack::watch>("watch", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<netstack::unwatch>("unwatch", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<netstack::longest_rest>("longest_rest", qos::module_api::MODULES_ONLY),
};

} // namespace netstack::detail

QOS_MODULE("netstack", netstack::detail::EXPORTS, netstack::detail::init);
