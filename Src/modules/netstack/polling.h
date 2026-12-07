#pragma once

// The one function that does the stack's work, step() (Docs/Tcp.md,
// "Receiving, sending and polling"): read every interface's device until
// it is empty (link::drain: one processor at a time per interface; a
// processor that finds another draining goes on), which delivers every
// frame to whoever it is for and only changes state; then run TCP's timers
// if one is due; then send what TCP has to send (each connection's
// segments, the queued resets). Connections of programs that ended are
// reset first. Every waiting loop calls it (receiving, the TCP exports,
// netterm through them): the stack has no threads and no network
// interrupts, so whoever waits, polls.

#include "interface.h"
#include "tcp_table.h"

#include <cstdint>

namespace netstack::polling {

// programs_mailbox: subscribed to programs::TOPIC (events::NONE: none)
void step(Interfaces &interfaces, TcpTable &tcp, std::uint32_t programs_mailbox);

// Between two steps of a waiting loop, when the last found nothing: rest
// the processor briefly (uptime::nap: halted, not spinning; REST_MICROSECONDS
// is how late a frame that arrives meanwhile is seen)
constexpr std::uint32_t REST_MICROSECONDS = 200;
void rest();

} // namespace netstack::polling
