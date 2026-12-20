#pragma once

// The one function that does the stack's work, step() (Docs/Tcp.md,
// "Receiving, sending and polling"): read every interface's device until
// it is empty (link::drain: one processor at a time per interface; a
// processor that finds another draining goes on), which delivers every
// frame to whoever it is for and only changes state; then run TCP's timers
// if one is due; then send what TCP has to send (each connection's
// segments, the queued resets) and the answers to pings. Connections of programs that ended are
// reset first. The boot processor's background work calls it (stack.cpp:
// at once after a card's interrupt, else at every tick), and every waiting
// loop first (receiving, the TCP exports, netterm through them); a waiting
// flow is then woken by whoever steps (waiters.h), or, while a card has no
// interrupt, looks itself after a rest.

#include "ip/echo_replies.h"
#include "link/interface.h"
#include "tcp/tcp_table.h"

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

// How long rest(start) would rest: microseconds
std::uint32_t rest_length(std::uint32_t start);

} // namespace netstack::polling
