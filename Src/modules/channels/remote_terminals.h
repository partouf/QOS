#pragma once
// The module channels' remote terminals (channels::open_remote): what other
// systems call pseudo-terminals. A program (sbin/sshd) makes one and is its
// far side: it takes what programs write there and gives what is typed.
// They have the numbers after the TERMINALS on the screen and are never
// shown, so no text is kept: what is written waits until it is taken, and
// so does who writes. Input has the same modes as theirs (input.h).

#include "qos/modules/channels.h"

#include <cstdint>
#include <span>

namespace channels::remote_terminals {

// Every terminal's number is below this, the remote ones' from TERMINALS on
constexpr std::uint32_t ALL_TERMINALS = TERMINALS + REMOTE_TERMINALS;
bool is_remote(std::uint32_t terminal);

bool init();

// The far side's, for owner only: channels::open_remote and so on
std::uint32_t open(std::uint32_t owner, Size size);	// ALL_TERMINALS: none is free
bool close(std::uint32_t owner, std::uint32_t terminal);
bool resize(std::uint32_t owner, std::uint32_t terminal, Size size);
std::uint32_t type(std::uint32_t owner, std::uint32_t terminal, std::span<const char> bytes);
std::uint32_t take(std::uint32_t owner, std::uint32_t terminal, std::span<char> out);
bool is_owner(std::uint32_t program, std::uint32_t terminal);
std::uint32_t ready(std::uint32_t owner, std::uint32_t terminal);	// channels::remote_ready
bool watch(std::uint32_t owner, std::uint32_t terminal);	// the calling flow is woken when that changes
void unwatch(std::uint32_t owner);
// All of program's closed: it ended
void owner_ended(std::uint32_t program);

// The near side's, for the programs whose streams lead there
std::uint32_t write(std::uint32_t terminal, std::span<const char> data);	// BROKEN: closed
std::uint32_t read(std::uint32_t terminal, std::span<char> data, std::uint32_t milliseconds);	// 0: closed, or its end typed
std::uint32_t available(std::uint32_t terminal);
std::uint32_t mode(std::uint32_t terminal);
void set_mode(std::uint32_t terminal, std::uint32_t modes, std::uint32_t by);
void reset_modes_of(std::uint32_t program);	// as input::reset_modes_of
Size size(std::uint32_t terminal);

} // namespace channels::remote_terminals
