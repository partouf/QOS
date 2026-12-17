#pragma once
// The module channels' table of connections: where each program's channels
// (IN, OUT, ERR) lead, a terminal or a file. A channel without one has the
// default (OUT and ERR: terminal 0, IN: nothing).
//
// A connection is made before its program runs (by the starter) and cleared
// after it ended (forget_ended), so while it runs only its own calls, on its
// one processor, use it. A file connection refers to an entry of files.h,
// which other programs' connections may share (with its position). The
// table's lock is held only for searching, claiming, filling and clearing
// entries, never during fs or the screen.

#include "remote_terminals.h"

#include "qos/modules/channels.h"

#include <cstdint>
#include <string_view>

namespace channels::connections {

enum class Kind : std::uint8_t {
	NONE,		// free slot
	CONSOLE,	// connect_console: OUT and ERR to terminal 0, IN nothing
	TERMINAL,	// attach_terminal: to the terminal, IN from the keyboard
	FILE,
	NOTHING,	// connect_file with NULL_DEVICE: reads give the end, writes go nowhere
};

struct Connection {
	Kind kind;
	std::uint32_t program;
	std::uint32_t channel;
	std::uint32_t terminal;	// TERMINAL
	bool has_read;	// TERMINAL's IN: read at least once, so its keys are kept
	std::uint32_t file;	// FILE: its entry in files.h
};

// The index of IN, the one channel that reads (the table keeps indices)
constexpr std::uint32_t IN_INDEX = static_cast<std::uint32_t>(channels::IN);

// Subscribe to programs::TOPIC (to learn which programs ended)
bool init();

// Forget the connections of programs that ended; lost_reader[t] is set for
// each terminal t whose reader (a TERMINAL IN) went with them; their remote
// terminals are closed
void forget_ended(bool (&lost_reader)[remote_terminals::ALL_TERMINALS]);

// program's connection for channel, nullptr if none
Connection *find(std::uint32_t program, std::uint32_t channel);

// The calling program's connection for channel if it is a terminal, marked
// as read from (so that terminal's keys are kept); nullptr if not
Connection *terminal_input(std::uint32_t channel);

// Whether a program reads terminal (an IN attached to it that it read
// from): only then is what is typed there kept and echoed (a program that
// takes the keys itself, like bin/typing, never reads its IN)
bool has_reader(std::uint32_t terminal);

// Whether any program's channel leads to terminal
bool leads_to(std::uint32_t terminal);

// program's channel to terminal (TERMINAL) or the console (CONSOLE)
bool connect(std::uint32_t program, std::uint32_t channel, Kind kind, std::uint32_t terminal);

// program's channel to the file path (it must exist): OUT and ERR at its
// end with append, IN from its start; or to a stream of the caller's family
// (fs::STREAMS): OUT and ERR as a writer, IN as a reader; or to NULL_DEVICE
bool connect_file(std::uint32_t program, std::uint32_t channel, std::string_view path, bool append);

// program's channels lead where from's do (each that has a connection: the
// same terminal, the console, or the same file entry, its position shared);
// false if the table is full (then program has none of them)
bool inherit(std::uint32_t program, std::uint32_t from);

} // namespace channels::connections
