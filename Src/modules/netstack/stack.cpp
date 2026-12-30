// The stack's state (stack.h)
#include "stack.h"

#include "configuration.h"
#include "calls/conversions.h"
#include "deliver.h"
#include "ip/echo_replies.h"
#include "link/link.h"
#include "polling.h"

#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/modules/netstack.h"
#include "qos/modules/programs.h"
#include "qos/modules/randomness.h"
#include "qos/modules/uptime.h"
#include "qos/spinlock.h"

#include <x86gprintrin.h>	// __rdtsc

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace netstack::stack::detail {

// Made by start()
Interfaces *interfaces;
Ports *ports;
TcpTable *tcp;
EchoReplies *echo_replies;
EchoRequests *echo_requests;
std::uint32_t programs_mailbox = events::NONE;	// programs::TOPIC: an ended program's connections go

// One processor steps at a time; a step asked for meanwhile is done by the
// one stepping, before it lets go (step())
qos::SpinLock stepping;
std::uint32_t is_step_wanted = 0;	// only atomically

// The boot processor's background work (uptime::in_background), at least
// at every tick: the stack moves on (frames read, TCP's timers, waiting
// flows woken) also while nobody calls it
void step_in_background(std::uintptr_t)
{
	netstack::stack::step();
}

// The secret of the initial sequence numbers (RFC 6528): from QKernel's
// module randomness (Docs/Random.md), the time stamp counter if it has no
// seed
std::uint64_t secret()
{
	std::uint64_t value = 0;
	if (randomness::fill(std::span<char>{reinterpret_cast<char *>(&value), sizeof(value)})) {
		return value;
	}
	return __rdtsc();
}

void receive_ipv4(Interface &interface, const qos::net::MacAddress &source, const std::span<const std::byte> packet)
{
	deliver::ipv4_packet(*ports, *tcp, *echo_replies, *echo_requests, interface, source, packet);
}

} // namespace netstack::stack::detail

namespace netstack::stack {

void start()
{
	detail::interfaces = new Interfaces;
	detail::ports = new Ports;
	detail::tcp = new TcpTable;
	detail::echo_replies = new EchoReplies;
	detail::echo_requests = new EchoRequests;
	static_cast<void>(configuration::apply_settings_file(*detail::interfaces));
	detail::tcp->start(configuration::read_tcp_settings(), detail::secret());
	detail::programs_mailbox = events::new_mailbox();
	if (detail::programs_mailbox == events::NONE
		|| events::subscribe(detail::programs_mailbox, events::find_topic(programs::TOPIC), events::ANY) == events::NONE) {
		debug::print("netstack: not told when programs end: their connections stay open\n");
	}
	link::set_ipv4_receiver(detail::receive_ipv4);
	if (!uptime::in_background(detail::step_in_background, 0)) {
		debug::print("netstack: no background step: the stack moves only while a program calls it\n");
	}
}

bool read_settings()
{
	return configuration::apply_settings_file(*detail::interfaces);
}

void step()
{
	__atomic_store_n(&detail::is_step_wanted, 1u, __ATOMIC_RELEASE);
	while (__atomic_load_n(&detail::is_step_wanted, __ATOMIC_ACQUIRE) != 0 && detail::stepping.try_lock()) {
		__atomic_store_n(&detail::is_step_wanted, 0u, __ATOMIC_RELEASE);
		polling::step(*detail::interfaces, *detail::tcp, *detail::echo_replies, detail::programs_mailbox);
		detail::stepping.unlock();
	}
}

void want_step()
{
	__atomic_store_n(&detail::is_step_wanted, 1u, __ATOMIC_RELEASE);
}

void step_if_wanted()
{
	if (__atomic_load_n(&detail::is_step_wanted, __ATOMIC_ACQUIRE) != 0) {
		step();
	}
}

Interfaces &interfaces()
{
	return *detail::interfaces;
}

Ports &ports()
{
	return *detail::ports;
}

TcpTable &tcp()
{
	return *detail::tcp;
}

EchoRequests &echo_requests()
{
	return *detail::echo_requests;
}

bool is_broadcast(const ipv4::Address address)
{
	if (detail::interfaces->owner_of(address) != nullptr) {
		return false;
	}
	const auto present = detail::interfaces->present();
	for (std::uint32_t i = 0; i < present.count; ++i) {
		if (present.interfaces[i]->is_addressed_to(address)) {
			return true;
		}
	}
	return false;
}

std::optional<InterfaceInfo> interface_info(const std::string_view driver, const std::uint32_t number)
{
	const auto settings = detail::interfaces->settings(driver, number);
	if (!settings || settings->address_count == 0) {
		return std::nullopt;
	}
	return InterfaceInfo{.gateway = conversions::from_ipv4(settings->gateway.value_or(ipv4::ANY)),
		.has_gateway = settings->gateway.has_value(), .has_device = detail::interfaces->find(driver, number) != nullptr,
		.address_count = static_cast<std::uint8_t>(settings->address_count), .reserved = 0};
}

std::optional<AddressInfo> address_info(const std::string_view driver, const std::uint32_t number,
	const std::uint32_t index)
{
	const auto settings = detail::interfaces->settings(driver, number);
	if (!settings || index >= settings->address_count) {
		return std::nullopt;
	}
	const auto &setting = settings->addresses[index];
	return AddressInfo{.address = conversions::from_ipv4(setting.address), .prefix_length = setting.prefix_length};
}

std::optional<FrameCounts> frame_counts(const std::string_view driver, const std::uint32_t number)
{
	const auto *interface = detail::interfaces->find(driver, number);
	return interface != nullptr ? std::optional{interface->frame_counts()} : std::nullopt;
}

} // namespace netstack::stack
