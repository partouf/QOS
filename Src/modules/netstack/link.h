#pragma once

// The link layer of an interface: Ethernet frames on its device, and ARP
// to find the MAC address of the next hop. Received frames are read by
// whoever polls (waiting for an ARP answer or a datagram): ARP is handled
// here, IPv4 packets go up to the receiver the module set, anything else
// is dropped.

#include "interface.h"
#include "ipv4.h"
#include "qos/modules/netstack.h"

#include <cstddef>
#include <span>

namespace netstack::link {

constexpr std::uint32_t ARP_TIMEOUT = 1000;	// milliseconds, for an answer
constexpr std::uint32_t ARP_RETRY = 250;	// milliseconds between requests

// Send the IPv4 packet in frame (frame: room for the Ethernet header, then
// the packet, whole) to next_hop on the interface's link: its MAC address
// found (ARP), the Ethernet header written, the frame handed to the device
[[nodiscard]] SendResult send_ipv4(Interface &interface, std::span<std::byte> frame, ipv4::Address next_hop);

// Where received IPv4 packets go (the payload of their frame, padding
// included: the packet knows its length)
using Ipv4Receiver = void (*)(Interface &interface, std::span<const std::byte> packet);
void set_ipv4_receiver(Ipv4Receiver receiver);

// Handle one received frame: ARP (remember the sender, answer requests for
// the interface's address), IPv4 to the receiver; anything else is dropped
void receive(Interface &interface, std::span<const std::byte> frame);

// Read one frame from the interface's device and handle it; whether there
// was one
bool poll(Interface &interface);

} // namespace netstack::link
