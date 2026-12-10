// Commands from clients ("ssh HOST ls etc"), carried out by bin/sh
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace sshd::commands {

struct Result {
	std::string out;	// what it wrote to its standard output
	std::string err;	// and to its standard error
	std::uint32_t status;	// sh's exit code: the last command's status ($?)
};

// Run command as a line of bin/sh, which reads it from a file (so with no
// prompt) and writes into two more, and wait until it ends. QOS can't lead
// a program's streams to another program yet (no pipes), so the files are
// the way: etc/sshd_in, etc/sshd_out and etc/sshd_err, made anew for each
// command and removed after it (sshd serves one command at a time). The
// command gets no input and starts in the root directory; status 127
// with a message in err if sh didn't start.
Result run(std::string_view command);

} // namespace sshd::commands
