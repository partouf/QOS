#pragma once

// The link layer of an interface: Ethernet frames on its device, and ARP
// to find the MAC address of the next hop. Received frames are read by
// whoever polls (drain: one processor at a time per interface, the others
// go on without waiting): ARP is handled here (its sender remembered,
// requests for the interface's addresses answered), IPv4 packets go up to
// the receiver the module set, with the MAC they came from, anything else
// is dropped.

#include "link/interface.h"
#include "ip/ipv4.h"
#include "qos/modules/netstack.h"

#include <cstddef>
#include <optional>
#include <span>

namespace netstack::link {

constexpr std::uint32_t ARP_TIMEOUT = 1000;	// milliseconds, for an answer
constexpr std::uint32_t ARP_RETRY = 250;	// milliseconds between requests

constexpr std::uint32_t MAX_DRAIN = 256;	// frames read in one drain (the rest wait for the next)

// Send the IPv4 packet in frame (frame: room for the Ethernet header, then
// the packet, whole) to next_hop on the interface's link: its MAC address
// found (resolve: may wait for ARP), the Ethernet header written, the
// frame handed to the device
[[nodiscard]] SendResult send_ipv4(Interface &interface, std::span<std::byte> frame, ipv4::Address next_hop);

// The same to a MAC address already known: never waits
[[nodiscard]] SendResult send_ipv4_to(Interface &interface, std::span<std::byte> frame, const qos::net::MacAddress &mac);

// next_hop's MAC address: known, or asked for with ARP, reading the device
// (drain) until the answer came or ARP_TIMEOUT passed; never sends anything
// else. Nothing if no answer came.
[[nodiscard]] std::optional<qos::net::MacAddress> resolve(Interface &interface, ipv4::Address next_hop);

// next_hop's MAC address if it is known now (the broadcast address's too)
[[nodiscard]] std::optional<qos::net::MacAddress> known_neighbour(Interface &interface, ipv4::Address next_hop);

// Ask for next_hop's MAC address (an ARP request), without waiting
void ask_neighbour(Interface &interface, ipv4::Address next_hop);

// Where received IPv4 packets go (the payload of their frame, padding
// included: the packet knows its length), with the MAC they came from
using Ipv4Receiver = void (*)(Interface &interface, const qos::net::MacAddress &source, std::span<const std::byte> packet);
void set_ipv4_receiver(Ipv4Receiver receiver);

// Read what the interface's device received, up to MAX_DRAIN frames, and
// handle each; whether any was read. If another processor drains it
// already, nothing (false) at once.
bool drain(Interface &interface);

} // namespace netstack::link
