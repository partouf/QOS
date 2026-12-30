#pragma once
// For user programs (Src/user/): starting other programs and asking how
// they are (the system calls RUN and STATUS, qos/abi/run.h,
// Docs/StartingPrograms.md). In Src/user/runtime/programs.cpp.
//
//   const auto started = qos::runtime::run("bin/ls"sv, {"etc"sv}, qos::run::Sharing::ALLOWED);
//   if (!started) { ... started.error() says why: NO_FILE, NO_CORE, ... }
//   const auto status = qos::runtime::status(*started);	// RUNNING, ENDED (exit_code), NO_PROGRAM
//
// run() tries once and answers at once: the program has started, or why
// not. Where it may run is always the caller's to say. It takes the
// caller's resource limits, and for each standard stream Streams names no
// file for, the caller's (the same terminal, or the same file at one
// shared position). status() answers at once too: to wait for a program
// to end, ask again, resting in between (qos::runtime::rest).

#include "qos/abi/run.h"
#include "qos/runtime/user.h"

#include <cstdint>
#include <expected>
#include <initializer_list>
#include <span>
#include <string_view>

namespace qos::runtime {

// Files for the new program's standard streams (they must exist); empty:
// the caller's stream. append: out and err written at the file's end.
struct Streams {
	std::string_view in = {};
	std::string_view out = {};
	std::string_view err = {};
	bool append = false;
	// the terminal the streams named here by no file lead to, instead of the
	// caller's: 0-7 only for programs of clearances 0 to 2; any program one it made
	// itself (channels::open_remote)
	std::uint32_t terminal = run::CALLERS_STREAMS;
};

// Start path with these arguments: its number, or why it didn't start.
// clearance: the clearance it runs with, the caller's (run::CALLERS_CLEARANCE) or one of
// less privilege (a higher number)
std::expected<std::uint32_t, run::Result> run(std::string_view path, std::span<const std::string_view> arguments,
	run::Sharing sharing, const Streams &streams = {}, std::uint32_t clearance = run::CALLERS_CLEARANCE);
std::expected<std::uint32_t, run::Result> run(std::string_view path, std::initializer_list<std::string_view> arguments,
	run::Sharing sharing, const Streams &streams = {}, std::uint32_t clearance = run::CALLERS_CLEARANCE);

// The same, as another user (uid, gid and further groups) instead of the
// caller's, which the programs started from it then have too. Only for
// clearances 0 to 2 (INVALID).
std::expected<std::uint32_t, run::Result> run_as(const User &user, std::string_view path, std::span<const std::string_view> arguments,
	run::Sharing sharing, const Streams &streams = {}, std::uint32_t clearance = run::CALLERS_CLEARANCE);

// Start a copy of this program (the system call COPY_PROGRAM), which goes on
// from here as well: the copy's number, and 0 in the copy; or why there is
// none. The copy has this program's memory as it is now (its own from then
// on), its standard streams, environment group and mounts; not its sockets,
// event subscriptions or threads: only the calling thread goes on in the
// copy (as POSIX's fork; the others' memory is copied as it was). At most as many of one family as the limit RLIMIT_NPROC
// (OVER_LIMIT). What fork (libposix) is made of.
std::expected<std::uint32_t, run::Result> copy(run::Sharing sharing);

struct ProgramStatus {
	run::Status status;
	std::uint32_t exit_code;	// once ENDED
};

// How the program with that number is now
ProgramStatus status(std::uint32_t program);

// End the program with this number, which this one started (or one of the
// programs it was started from), and every program started from it: each
// ends at its next call into the kernel, or at once if it runs in ring 3
// (an interrupt to its core), with exit code 128 + 9 (status() says
// when). The system call END.
run::EndResult end(std::uint32_t program);

// The result as text ("no such file", "no free processor", ...), for messages
std::string_view describe(run::Result result);

// Give the core away for about microseconds (the system call YIELD): what
// to do between two status() calls
void rest(std::uint32_t microseconds);

} // namespace qos::runtime
