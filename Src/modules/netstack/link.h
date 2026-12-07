#pragma once

// The link layer of an interface: Ethernet frames on its device, and ARP
// to find the MAC address of the next hop. There is no receive path yet:
// frames are only read while waiting for an ARP answer, and only ARP is
// handled (other frames that arrive meanwhile are dropped).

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

// Handle one received frame: ARP (remember the sender, answer requests for
// the interface's address); anything else is dropped for now
void receive(Interface &interface, std::span<const std::byte> frame);

} // namespace netstack::link
