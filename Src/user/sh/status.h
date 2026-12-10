// The status of the last command ($?): a builtin's, why a program didn't
// start, or the exit code of the last program started, asked for from
// QOS when it is wanted
#pragma once

#include <cstdint>

namespace sh::status {

constexpr std::uint32_t SUCCESS = 0;
constexpr std::uint32_t FAILURE = 1;
constexpr std::uint32_t USAGE = 2;		// a builtin used wrongly
constexpr std::uint32_t NOT_EXECUTABLE = 126;	// found, but couldn't be run
constexpr std::uint32_t NOT_FOUND = 127;

// The last command's status was code (a builtin's, or a program's that
// didn't start)
void set(std::uint32_t code);

// The last command started the program with this number: its exit code is
// asked for (STATUS) when last() is
void started(std::uint32_t program);

// It ended with exit_code, as the shell saw while it waited: what last()
// gives once QOS no longer knows the program (its entry reused)
void ended(std::uint32_t exit_code);

// The last command's status: for a program, its exit code from QOS now
// (FAILURE while it still runs); else what set() was given
std::uint32_t last();

} // namespace sh::status
