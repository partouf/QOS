#pragma once

// The one function that does the stack's work, step() (Docs/Tcp.md,
// "Receiving, sending and polling"): read every interface's device until
// it is empty (link::drain: one processor at a time per interface; a
// processor that finds another draining goes on), which delivers every
// frame to whoever it is for and only changes state; then run TCP's timers
// if one is due; then send what TCP has to send (each connection's
// segments, the queued resets) and the answers to pings. Connections of programs that ended are
// reset first. Every waiting loop calls it (receiving, the TCP exports,
// netterm through them): the stack has no threads and no network
// interrupts, so whoever waits, polls.

#include "echo_replies.h"
#include "interface.h"
#include "tcp_table.h"

#include <cstdint>

namespace netstack::polling {

// programs_mailbox: subscribed to programs::TOPIC (events::NONE: none)
void step(Interfaces &interfaces, TcpTable &tcp, EchoReplies &echo_replies, std::uint32_t programs_mailbox);

// A segment or datagram for this machine came, or one went out
void note_traffic();

// Between two steps of a loop that waits since start (uptime::milliseconds),
// when the last found nothing: rest the processor (uptime::nap: halted, not
// spinning, or the others on a shared core run). Briefly while an answer may
// come any moment, longer the longer nothing came for this loop or at all:
// how late a frame that arrives meanwhile is seen.
void rest(std::uint32_t start);

} // namespace netstack::polling
