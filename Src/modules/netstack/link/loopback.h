#pragma once

// The loopback device: a qos::net::NetworkDevice whose frames come back to
// it. send() queues the frame, receive() hands back the oldest. netstack
// adds it to netdev as "loopback 0" when it starts, and etc/network.conf
// gives it its address ("loopback 0 127.0.0.1/8"). Above it everything
// works as on a card, without a case of its own: routing picks it for its
// network, ARP's request for its own address comes back and is answered (its
// MAC is 00:00:00:00:00:00, as Linux's lo), TCP and UDP go through it. A
// frame sent asks for a step (its interrupt, so to say): the step going on
// goes round again, or the call that sent it steps. A frame that finds the queue full is refused, as a card's full
// ring would.

#include <cstdint>

namespace netstack::loopback {

constexpr std::uint32_t QUEUED_FRAMES = 64;

using FrameSent = void (*)();	// called for every frame, with any lock held

// Makes the device and adds it to netdev; false (with nothing added) if
// there is no memory or netdev refuses
[[nodiscard]] bool add(FrameSent frame_sent);

} // namespace netstack::loopback
