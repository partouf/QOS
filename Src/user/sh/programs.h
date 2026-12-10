// Running programs from the shell
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace sh::programs {

// The path QOS runs command from (from the root, without a leading '/').
// A command with a '/' is taken from the working directory ("./ls" in /bin
// is "bin/ls", as are "/bin/ls" and "../bin/ls" in /etc; "." and ".."
// worked out, realpath). One without (a name, "ls") is looked for in the
// directories of $PATH, ':'-separated, in order (an empty one is the
// working directory). Either way, the file must be executable. nullopt if
// there is none: errno ENOENT, or EACCES for a file that isn't executable.
std::optional<std::string> find(std::string_view command);

// find(), with sh's message on the standard error if there is nothing to
// run ("sh: ls: command not found", "sh: ./x: No such file or directory")
std::optional<std::string> path(std::string_view command);

// Run the program at path with arguments and wait for it to end. It runs
// only on a shared core (Sharing::ONLY: "no free processor" if there is
// none), with the shell's streams, limits and group; the shell rests while
// it waits, so the core's other programs go on, and says so when it ends
// with an exit code other than 0. The status ($?, status.h): the program
// started, or why it didn't start (NOT_FOUND, NOT_EXECUTABLE).
// Its status, which run() also leaves as $?.
std::uint32_t run(std::string_view path, std::span<const std::string_view> arguments);

} // namespace sh::programs
