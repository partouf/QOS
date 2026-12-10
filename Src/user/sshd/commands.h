// Commands from clients ("ssh HOST ls etc"), carried out by bin/sh
#pragma once

#include <cstdint>
#include <functional>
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
// the way: etc/sshd_in, etc/sshd_out and etc/sshd_err, which the image
// holds, of sshd's group (sshd runs in group 5 and can't make files in
// etc), emptied before and after each command (sshd serves one command at
// a time). sh, and what it runs, are in sshd's group too: they may read
// the system's files, not change them. The command gets no input and
// starts in the root directory; status 127 with a message in err if sh
// didn't start. While it runs, is_abandoned is asked about twice a second
// (the client went away): then, or after MAX_SECONDS, the command and what
// it started are ended (qos::runtime::end: at their next call into the
// kernel, status 137), with a line on err saying why.
Result run(std::string_view command, const std::function<bool()> &is_abandoned);

constexpr std::uint32_t MAX_SECONDS = 600;	// a command's time

} // namespace sshd::commands
