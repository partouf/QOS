#pragma once
// A granted command: the program the caller named, with its arguments as
// they are (no shell), with the granted clearance, in an
// environment group of its own (sudod's variables, the caller's working
// directory), its standard streams led to three streams of fs (fs::STREAMS)
// that sudod reads and writes, relaying them to the caller's socket.
#include "identities.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sudod::commands {

class Command {
public:
	Command() = default;
	~Command();
	Command(const Command &) = delete;
	Command &operator=(const Command &) = delete;

	// Whether it started; if not, why
	// command: the program (a bare name: /sbin or /bin, else a path, from
	// directory if relative), then its arguments. A bare "kill" isn't
	// started: sudod ends the programs itself (a daemon may: QKernel's END),
	// only those of clearance or a less privileged one, and says so as the
	// command would (sbin/kill's words and exit codes)
	bool start(const std::vector<std::string> &command, std::string_view directory, std::uint32_t clearance, std::string &why);
	// The same, as identity: in its directory, with its clearance and variables
	bool start_as(const identities::Identity &identity, const std::vector<std::string> &command, std::string &why);

	// After start() failed: the exit code sh gives for that (126: found but
	// can't be run, 127: not found)
	std::uint32_t exit_code_if_not_started() const;

	// What the caller types, for the command's input; then its end
	void add_input(std::string_view bytes);
	void end_input();

	// Input moved on, output taken: what the command wrote to its output and
	// error streams since (at most about room bytes of the two). Whether
	// anything moved.
	// How much of its input the command took since the last call
	std::uint32_t taken_input();
	bool relay(std::string &output, std::string &errors, std::uint32_t room);

	// Its exit code, once it and everything that could still write to its
	// streams have ended and all of it was taken
	std::optional<std::uint32_t> exit_code();

private:
	std::string path_of(std::string_view end) const;
	void let_go_of_all();
	bool start(const std::vector<std::string> &command, std::string_view directory, std::uint32_t clearance,
		const identities::Identity *identity, std::string &why);
	bool pass_input();
	bool take(const std::string &path, bool &is_open, std::string &into, std::uint32_t room);

	std::uint32_t exit_code_if_not_started_ = 0;
	std::uint32_t number_ = 0;	// this sudod's count of commands, for the streams' names
	std::optional<std::uint32_t> program_;
	std::string in_;
	std::string out_;
	std::string err_;
	// the ends sudod holds itself (fs::hold), which keep the streams open
	// for the command after their names are gone
	bool holds_in_ = false;
	bool holds_out_ = false;
	bool holds_err_ = false;
	std::string input_;	// typed, not yet in the input stream
	std::uint32_t taken_ = 0;
	std::optional<identities::Presence> presence_;
	bool is_input_ended_ = false;
	bool is_out_open_ = true;
	bool is_err_open_ = true;
	std::optional<std::uint32_t> exit_code_;
	// kill's answer, done in sudod: relayed before (instead of) a program's
	std::string own_output_;
	std::string own_errors_;

	void kill(const std::vector<std::string> &command, std::uint32_t clearance);
};

} // namespace sudod::commands
