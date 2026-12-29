#pragma once

// The interface of the module netterm (Src/modules/netterm/): a terminal
// of the module channels served over UDP and telnet. A UDP client sends
// datagrams to the port: each is typed into the terminal as whole lines
// (what a program reading the terminal gets); the last sender is the UDP
// client (netcat: nc -u ADDRESS PORT). A telnet client connects to the
// telnet port (telnet ADDRESS PORT): every option is refused, so it sends
// a line at a time and echoes locally; its lines are typed into the
// terminal too; one telnet client at a time, a new one replaces the old.
// What is written to the terminal goes to both clients. Plain C++: it
// needs nothing from QOS.
//
// A module only runs when called: sbin/nettermd calls serve, which keeps
// its processor (as programs waiting for input do).

#include <cstdint>

namespace netterm {

// netterm::serve(port, telnet_port, terminal) -> false at once if the UDP
// port can't be bound or the telnet port listened on (on every address;
// telnet_port 0: no telnet) or the terminal doesn't exist; otherwise
// serves it for good. Programs of clearances 0 to 2 only (sbin/nettermd, a
// daemon): another is ended when it calls it.
[[nodiscard]] bool serve(std::uint32_t port, std::uint32_t telnet_port, std::uint32_t terminal);

} // namespace netterm
