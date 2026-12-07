#pragma once

// The interface of the module netterm (Src/modules/netterm/netterm_module.cpp):
// a terminal of the module channels served over UDP. A client sends
// datagrams to the port: each is typed into the terminal as whole lines
// (what a program reading the terminal gets); what is written to the
// terminal is sent back to the client in datagrams. The last sender is the
// client. Works with netcat from another machine: nc -u ADDRESS PORT.
// Plain C++: it needs nothing from QOS.
//
// A module only runs when called: bin/nettermd calls serve, which keeps
// its processor (as programs waiting for input do).

#include <cstdint>

namespace netterm {

// netterm::serve(port, terminal) -> false at once if the port can't be
// bound (on every address) or the terminal doesn't exist; otherwise serves
// it for good. Open to programs (bin/nettermd).
bool serve(std::uint32_t port, std::uint32_t terminal);

} // namespace netterm
