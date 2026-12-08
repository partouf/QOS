#pragma once
// The terminal server (server.cpp): binds the UDP port and listens on the
// telnet port in netstack (every address), and loops: one consumer of the
// terminal's output (channels::take_output moves it out) on one
// processor. A datagram that arrives within POLL milliseconds is injected
// into the terminal and its sender becomes the UDP client; a telnet
// connection is accepted (a new one replaces the old: one telnet client at
// a time), what it sends goes through the telnet layer (telnet.h: options
// refused, whole lines) into the terminal; whatever the terminal wrote
// meanwhile goes to both clients. No session, no login.
#include "qos/modules/channels.h"

#include <cstdint>

namespace netterm::server {

// Serves terminal (watched already) from now on; false if the port or the
// telnet port (0: none) can't be had
bool run(std::uint16_t port, std::uint16_t telnet_port, channels::Terminal terminal);

} // namespace netterm::server
