// Running programs from the shell
#pragma once

#include "words.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sh::programs {

// The path QOS runs command from (from the root, without a leading '/').
// A command with a '/' is taken from the working directory ("./ls" in /bin
// is "bin/ls", as are "/bin/ls" and "../bin/ls" in /etc; "." and ".."
// worked out). One without (a name, "ls") is looked for in the
// directories of $PATH, ':'-separated, in order (an empty one is the
// working directory). Either way, the file must be executable.
enum class NotRun {
	NOT_FOUND,	// no such file (for a name: in none of $PATH's directories)
	NOT_EXECUTABLE,	// a file, but not a program (fs::EXECUTABLE)
};
std::expected<std::string, NotRun> find(std::string_view command);

// find(), with sh's message on the standard error if there is nothing to
// run ("sh: ls: command not found", "sh: ./x: no such file")
std::expected<std::string, NotRun> path(std::string_view command);

// Run the program at path with arguments and wait for it to end; a Linux
// program with bin/linux (Docs/LinuxPrograms.md). It runs
// only on a shared core (Sharing::ONLY: "no free processor" if there is
// none), with the shell's streams, limits and group; the shell rests while
// it waits, so the core's other programs go on, and says so when it ends
// with an exit code other than 0. The status ($?, status.h): the program
// started, or why it didn't start (NOT_FOUND, NOT_EXECUTABLE).
// Its status, which run() also leaves as $?.
std::uint32_t run(std::string_view path, std::span<const std::string_view> arguments);

// One program of a pipeline
struct Part {
	std::string path;	// empty: none, only its files are made
	std::vector<std::string_view> arguments;
	const words::Redirection *in;
	const words::Redirection *out;
	const words::Redirection *err;
};

// Run the programs of a pipeline at the same time, where run() would, and
// wait for all: what one writes the next one reads (through streams of fs,
// Docs/FsLayers.md), unless a file is named for it. The status is the last
// one's; if a file can't be used none is started (FAILURE), if a program
// can't be, the ones after it aren't either.
void run(std::span<const Part> pipeline);

} // namespace sh::programs
