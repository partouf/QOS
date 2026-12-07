// The ring 0 module netstack: IPv4, UDP and TCP over the network devices of
// the module netdev (interface: qos/modules/netstack.h). This file is only the
// exports: it turns their plain types into the stack's and calls the
// layers, each in files of its own:
//
//   protocols (bytes in, bytes out; tested on the host): byte_order.h,
//     checksum, ipv4, udp, ethernet, arp, neighbours; TCP's tcp_sequence.h,
//     tcp_segment, tcp_timer, byte_ring and the state machine
//     tcp_connection
//   settings_file: the text of etc/network.conf, line by line (host-tested)
//   tcp_settings: TCP's numbers and the text of etc/tcp.conf (host-tested)
//   configuration: those files read and applied when the module starts
//   interface: a device with its addresses, gateway and neighbours; the
//     table of them
//   routing: which interface, source address and next hop a packet takes
//   link: Ethernet frames and ARP on an interface's device; received IPv4
//     goes up to deliver
//   deliver: a received IPv4 packet, as a UDP datagram to its binding, as a
//     TCP segment to the TCP table (receiving never sends)
//   ports: the bindings (local address or any, port, maybe a remote) and
//     what each received; port_allocator.h: free ports
//   tcp_table: TCP's slots, listeners, resets to send, timers, owners
//   polling: step(), the stack's work: drain the devices, TCP's timers and
//     output; every waiting loop calls it
//   receiving: waiting for a datagram (stepping)
//   transmit: the IPv4 part of sending; a UDP datagram assembled along a
//     route and handed to the link
#include "configuration.h"
#include "deliver.h"
#include "interface.h"
#include "link.h"
#include "polling.h"
#include "ports.h"
#include "receiving.h"
#include "routing.h"
#include "tcp_table.h"
#include "transmit.h"
#include "qos/modules/events.h"
#include "qos/modules/netstack.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"
#include "qos/abi/module_api.h"

#include <cpuid.h>
#include <immintrin.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace netstack::detail {

// Made by init() (no global constructors in a module)
Interfaces *interfaces;
Ports *ports;
TcpTable *tcp;
std::uint32_t programs_mailbox = events::NONE;	// programs::TOPIC: an ended program's connections go

void step()
{
	polling::step(*interfaces, *tcp, programs_mailbox);
}

constexpr std::uint32_t RANDOM_RETRIES = 32;

[[gnu::target("rdseed")]] bool seed_64(std::uint64_t &value)
{
	for (std::uint32_t i = 0; i < RANDOM_RETRIES; ++i) {
		unsigned int low = 0;
		unsigned int high = 0;
		if (_rdseed32_step(&low) != 0 && _rdseed32_step(&high) != 0) {
			value = std::uint64_t{high} << 32 | low;
			return true;
		}
	}
	return false;
}

[[gnu::target("rdrnd")]] bool random_64(std::uint64_t &value)
{
	for (std::uint32_t i = 0; i < RANDOM_RETRIES; ++i) {
		unsigned int low = 0;
		unsigned int high = 0;
		if (_rdrand32_step(&low) != 0 && _rdrand32_step(&high) != 0) {
			value = std::uint64_t{high} << 32 | low;
			return true;
		}
	}
	return false;
}

// The secret of the initial sequence numbers (RFC 6528): RDSEED or RDRAND
// where the CPU has them, the time stamp counter otherwise
std::uint64_t secret()
{
	unsigned int eax = 0;
	unsigned int ebx = 0;
	unsigned int ecx = 0;
	unsigned int edx = 0;
	std::uint64_t value = 0;
	if (__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) != 0 && (ebx & bit_RDSEED) != 0 && seed_64(value)) {
		return value;
	}
	if (__get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0 && (ecx & bit_RDRND) != 0 && random_64(value)) {
		return value;
	}
	return __rdtsc();
}


ipv4::Address address_of(const Address &address)
{
	return ipv4::Address{address.octets[0], address.octets[1], address.octets[2], address.octets[3]};
}

Address octets_of(const ipv4::Address address)
{
	return Address{{address.octet(0), address.octet(1), address.octet(2), address.octet(3)}};
}

udp::Endpoint endpoint_of(const Endpoint &endpoint)
{
	return udp::Endpoint{address_of(endpoint.address), udp::Port{endpoint.port}};
}

tcp::Endpoint tcp_endpoint_of(const Endpoint &endpoint)
{
	return tcp::Endpoint{address_of(endpoint.address), tcp::Port{endpoint.port}};
}

std::uint32_t failure(const TcpError error)
{
	return static_cast<std::uint32_t>(error) + 1;
}

template <typename T>
bool copy_from(const std::span<const char> bytes, T &out)
{
	if (bytes.size() != sizeof(T)) {
		return false;
	}
	memcpy(&out, bytes.data(), sizeof(T));
	return true;
}

template <typename T>
bool copy_to(const std::span<char> bytes, const T &value)
{
	if (bytes.size() != sizeof(T)) {
		return false;
	}
	memcpy(bytes.data(), &value, sizeof(T));
	return true;
}

// Whether address is a broadcast address of this host's networks (or
// 255.255.255.255), rather than one of its addresses
bool is_broadcast(const ipv4::Address address)
{
	if (interfaces->owner_of(address) != nullptr) {
		return false;
	}
	const auto present = interfaces->present();
	for (std::uint32_t i = 0; i < present.count; ++i) {
		if (present.interfaces[i]->is_addressed_to(address)) {
			return true;
		}
	}
	return false;
}

void receive_ipv4(Interface &interface, const qos::net::MacAddress &source, const std::span<const std::byte> packet)
{
	deliver::ipv4_packet(*ports, *tcp, interface, source, packet);
}

std::uint32_t init(const qos::module_api::Environment &)
{
	interfaces = new Interfaces;
	ports = new Ports;
	tcp = new TcpTable;
	configuration::apply_settings_file(*interfaces);
	tcp->start(configuration::read_tcp_settings(), secret());
	programs_mailbox = events::new_mailbox();
	if (programs_mailbox != events::NONE) {
		events::subscribe(programs_mailbox, events::find_topic(programs::TOPIC), events::ANY);
	}
	link::set_ipv4_receiver(receive_ipv4);
	return 0;
}

} // namespace netstack::detail

bool netstack::interface(const std::string_view driver, const std::uint32_t number, const std::span<char> out)
{
	const auto settings = detail::interfaces->settings(driver, number);
	if (!settings) {
		return false;
	}
	const InterfaceInfo info{.gateway = detail::octets_of(settings->gateway.value_or(ipv4::ANY)),
		.has_gateway = settings->gateway.has_value(), .has_device = detail::interfaces->find(driver, number) != nullptr,
		.address_count = static_cast<std::uint8_t>(settings->address_count), .reserved = 0};
	return detail::copy_to(out, info);
}

bool netstack::address(const std::string_view driver, const std::uint32_t number, const std::uint32_t index,
	const std::span<char> out)
{
	const auto settings = detail::interfaces->settings(driver, number);
	if (!settings || index >= settings->address_count) {
		return false;
	}
	const auto &setting = settings->addresses[index];
	return detail::copy_to(out, AddressInfo{.address = detail::octets_of(setting.address),
		.prefix_length = setting.prefix_length});
}

std::uint32_t netstack::bind(const std::span<const char> setup)
{
	BindSetup given;
	if (!detail::copy_from(setup, given)) {
		return static_cast<std::uint32_t>(Binding::NONE);
	}
	const auto local = detail::address_of(given.local.address);
	const auto local_address = local == ipv4::ANY ? std::nullopt : std::optional{local};
	if (local_address && detail::interfaces->owner_of(*local_address) == nullptr) {
		return static_cast<std::uint32_t>(Binding::NONE);	// not an address of this host
	}
	const auto remote = given.has_remote ? std::optional{detail::endpoint_of(given.remote)} : std::nullopt;
	return static_cast<std::uint32_t>(
		detail::ports->bind(local_address, udp::Port{given.local.port}, remote).value_or(Binding::NONE));
}

std::uint32_t netstack::local_port(const std::uint32_t binding)
{
	const auto bound = detail::ports->find(static_cast<Binding>(binding));
	return bound ? bound->port.value : 0;
}

bool netstack::unbind(const std::uint32_t binding)
{
	return detail::ports->unbind(static_cast<Binding>(binding));
}

std::uint32_t netstack::send_udp(const std::uint32_t binding, const std::span<const char> destination,
	const std::span<const char> payload)
{
	Destination given;
	const auto bound = detail::ports->find(static_cast<Binding>(binding));
	if (!detail::copy_from(destination, given) || !bound) {
		return static_cast<std::uint32_t>(SendResult::BAD_ARGUMENTS);
	}
	const auto remote = detail::endpoint_of(given.to);
	auto source = bound->address;
	const auto from = detail::address_of(given.from);
	if (from != ipv4::ANY && !detail::is_broadcast(from)) {	// a broadcast: what a broadcast was sent to; choose
		if ((bound->address && *bound->address != from) || detail::interfaces->owner_of(from) == nullptr) {
			return static_cast<std::uint32_t>(SendResult::BAD_ARGUMENTS);	// not the binding's, or not this host's
		}
		source = from;
	}
	const auto route = routing::route(*detail::interfaces, remote.address, source);
	if (!route) {
		return static_cast<std::uint32_t>(route.error());
	}
	return static_cast<std::uint32_t>(transmit::udp_datagram(*route, bound->port, remote, std::as_bytes(payload)));
}

std::uint32_t netstack::receive_udp(const std::uint32_t binding, const std::span<char> buffer, const std::span<char> info,
	const std::uint32_t timeout_ms)
{
	if (info.size() != sizeof(ReceivedInfo)) {
		return static_cast<std::uint32_t>(ReceiveResult::BAD_ARGUMENTS);
	}
	const auto datagram = receiving::wait_for_datagram(*detail::ports, detail::step, static_cast<Binding>(binding),
		timeout_ms);
	if (!datagram) {
		return static_cast<std::uint32_t>(datagram.error());
	}
	const auto &payload = datagram->payload;
	const std::size_t copied = payload.size() < buffer.size() ? payload.size() : buffer.size();
	memcpy(buffer.data(), payload.data(), copied);
	detail::copy_to(info, ReceivedInfo{.size = static_cast<std::uint32_t>(copied),
		.source = {detail::octets_of(datagram->source.address), datagram->source.port.value},
		.local = detail::octets_of(datagram->local), .truncated = copied < payload.size(), .reserved = 0});
	return static_cast<std::uint32_t>(ReceiveResult::RECEIVED);
}

std::uint32_t netstack::tcp_listen(const std::span<const char> setup)
{
	ListenSetup given;
	if (!detail::copy_from(setup, given)) {
		return static_cast<std::uint32_t>(Listener::NONE);
	}
	const auto local = detail::tcp_endpoint_of(given.local);
	const auto address = local.address == ipv4::ANY ? std::nullopt : std::optional{local.address};
	if (address && detail::interfaces->owner_of(*address) == nullptr) {
		return static_cast<std::uint32_t>(Listener::NONE);	// not an address of this host
	}
	const auto listener = detail::tcp->listen({.address = address, .port = local.port, .backlog = given.backlog,
		.send_buffer = given.send_buffer, .receive_buffer = given.receive_buffer, .owner = programs::current()});
	return static_cast<std::uint32_t>(listener.value_or(Listener::NONE));
}

bool netstack::tcp_unlisten(const std::uint32_t listener)
{
	const bool was_listening = detail::tcp->unlisten(static_cast<Listener>(listener), uptime::milliseconds());
	detail::step();
	return was_listening;
}

std::uint32_t netstack::tcp_accept(const std::uint32_t listener, const std::span<char> info, const std::uint32_t timeout_ms)
{
	if (info.size() != sizeof(ConnectionInfo)) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	const auto start = uptime::milliseconds();
	for (;;) {
		detail::step();
		const auto accepted = detail::tcp->accept(static_cast<Listener>(listener));
		if (!accepted) {
			return detail::failure(accepted.error());
		}
		if (*accepted) {
			detail::copy_to(info, **accepted);
			return 0;
		}
		if (uptime::milliseconds() - start >= timeout_ms) {
			return detail::failure(TcpError::TIMED_OUT);
		}
		asm volatile("pause");
	}
}

std::uint32_t netstack::tcp_connect(const std::span<const char> setup, const std::span<char> info)
{
	ConnectSetup given;
	if (!detail::copy_from(setup, given) || info.size() != sizeof(ConnectionInfo)) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	const auto remote = detail::tcp_endpoint_of(given.remote);
	const auto local = detail::tcp_endpoint_of(given.local);
	if (remote.port == tcp::Port{0} || remote.address == ipv4::ANY || detail::is_broadcast(remote.address)) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	const auto bound = local.address == ipv4::ANY ? std::nullopt : std::optional{local.address};
	const auto route = routing::route(*detail::interfaces, remote.address, bound);
	if (!route) {
		return detail::failure(route.error() == SendResult::NO_ROUTE ? TcpError::NO_ROUTE : TcpError::NO_INTERFACE);
	}
	// the next hop's MAC now, outside every lock: TCP never waits for ARP later
	const auto mac = link::resolve(*route->interface, route->next_hop);
	if (!mac) {
		return detail::failure(TcpError::NO_NEIGHBOUR);
	}
	const auto opened = detail::tcp->connect({.path = {.interface = route->interface, .source = route->source,
		.next_hop = route->next_hop, .mac = *mac}, .remote = remote, .local_port = local.port,
		.send_buffer = given.send_buffer, .receive_buffer = given.receive_buffer, .timeout = given.timeout_ms,
		.owner = programs::current()}, uptime::milliseconds());
	if (!opened) {
		return detail::failure(opened.error());
	}
	const auto connection = opened->connection;
	for (;;) {
		detail::step();
		const auto status = detail::tcp->status(connection);
		if (!status) {
			return detail::failure(TcpError::NO_CONNECTION);
		}
		if (status->state == tcp::State::CLOSED) {
			detail::tcp->close(connection, uptime::milliseconds());	// lets the slot go
			return detail::failure(status->error);
		}
		if (status->state != tcp::State::SYN_SENT && status->state != tcp::State::SYN_RECEIVED) {
			detail::copy_to(info, *opened);
			return 0;
		}
		asm volatile("pause");
	}
}

std::uint32_t netstack::tcp_send(const std::uint32_t connection, const std::span<const char> data,
	const std::span<char> info, const std::uint32_t timeout_ms)
{
	if (info.size() != sizeof(TransferInfo)) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	const auto start = uptime::milliseconds();
	for (;;) {
		detail::step();	// what the cards hold first (acknowledgements make room), also with a timeout of 0
		const auto taken = detail::tcp->send(static_cast<Connection>(connection), std::as_bytes(data),
			uptime::milliseconds());
		if (!taken) {
			return detail::failure(taken.error());
		}
		if (*taken > 0 || data.empty()) {
			detail::step();	// out it goes
			detail::copy_to(info, TransferInfo{.size = *taken});
			return 0;
		}
		if (uptime::milliseconds() - start >= timeout_ms) {
			return detail::failure(TcpError::TIMED_OUT);
		}
		asm volatile("pause");
	}
}

std::uint32_t netstack::tcp_receive(const std::uint32_t connection, const std::span<char> buffer,
	const std::span<char> info, const std::uint32_t timeout_ms)
{
	if (info.size() != sizeof(TransferInfo) || buffer.empty()) {
		return detail::failure(TcpError::BAD_ARGUMENTS);
	}
	const auto start = uptime::milliseconds();
	for (;;) {
		detail::step();	// what the cards hold first, also with a timeout of 0 (poll, select)
		const auto read = detail::tcp->receive(static_cast<Connection>(connection), std::as_writable_bytes(buffer),
			uptime::milliseconds());
		if (!read) {
			return detail::failure(read.error());
		}
		if (*read > 0) {
			detail::step();	// a window update, maybe
			detail::copy_to(info, TransferInfo{.size = *read});
			return 0;
		}
		const auto status = detail::tcp->status(static_cast<Connection>(connection));
		if (status && status->has_peer_closed && status->readable == 0) {
			detail::copy_to(info, TransferInfo{.size = 0});	// the end
			return 0;
		}
		if (uptime::milliseconds() - start >= timeout_ms) {
			return detail::failure(TcpError::TIMED_OUT);
		}
		asm volatile("pause");
	}
}

bool netstack::tcp_close(const std::uint32_t connection)
{
	const bool was_open = detail::tcp->close(static_cast<Connection>(connection), uptime::milliseconds());
	detail::step();
	return was_open;
}

bool netstack::tcp_abort(const std::uint32_t connection)
{
	const bool was_open = detail::tcp->abort(static_cast<Connection>(connection), uptime::milliseconds());
	detail::step();
	return was_open;
}

bool netstack::tcp_settings(const std::span<char> out)
{
	const auto &settings = detail::tcp->settings();
	TcpSettingsInfo info{};
	std::uint32_t *field = &info.connect_timeout;
	for (const auto &setting : tcp::setting_descriptions()) {
		*field++ = settings.*setting.member;	// TcpSettingsInfo has them in this order
	}
	return detail::copy_to(out, info);
}

namespace netstack::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<char>)>(
		netstack::interface)>("interface"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::uint32_t, std::span<char>)>(
		netstack::address)>("address"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>)>(netstack::bind)>("bind",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t)>(netstack::local_port)>("local_port",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netstack::unbind)>("unbind",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<const char>, std::span<const char>)>(
		netstack::send_udp)>("send_udp", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<char>, std::span<char>, std::uint32_t)>(
		netstack::receive_udp)>("receive_udp", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>)>(netstack::tcp_listen)>(
		"tcp_listen"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netstack::tcp_unlisten)>("tcp_unlisten",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<char>, std::uint32_t)>(
		netstack::tcp_accept)>("tcp_accept",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>, std::span<char>)>(
		netstack::tcp_connect)>("tcp_connect",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<const char>, std::span<char>,
		std::uint32_t)>(netstack::tcp_send)>("tcp_send",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<char>, std::span<char>,
		std::uint32_t)>(netstack::tcp_receive)>("tcp_receive",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netstack::tcp_close)>("tcp_close",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netstack::tcp_abort)>("tcp_abort",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::span<char>)>(netstack::tcp_settings)>("tcp_settings"),
};

} // namespace netstack::detail

QOS_MODULE("netstack", netstack::detail::EXPORTS, netstack::detail::init);
