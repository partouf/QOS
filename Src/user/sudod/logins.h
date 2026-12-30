#pragma once
// A user logged in on a terminal: the user's shell started there with the
// user's uid, groups and clearance and an environment of its own.
#include "identities.h"
#include "protocol.h"

#include <cstdint>
#include <optional>
#include <string>

namespace sudod::logins {

// Whether nobody can log in: then the first to ask makes a user. False too
// if etc/passwd can't be read
bool is_first();

class Login {
public:
	Login() = default;
	~Login();	// ends the shell if it still runs
	Login(const Login &) = delete;
	Login &operator=(const Login &) = delete;

	// Both: why not, for the caller; empty if the shell runs, log then a line
	// about it.
	// On the terminal the caller's input is, by name and password (a wrong
	// name and a wrong password alike). payload: a LOGIN's, or a FIRST_LOGIN's
	std::string start(std::uint32_t caller, sudo::protocol::Kind kind, const std::string &payload, std::string &log);
	// On that terminal, for one proven already
	std::string start_on(std::uint32_t terminal, const identities::Identity &identity, std::string &log);

	std::uint32_t clearance() const { return clearance_; }

	// The shell's, once it ended
	std::optional<std::uint32_t> exit_code();

private:
	std::uint32_t clearance_ = 0;
	std::optional<identities::Presence> presence_;
	std::optional<std::uint32_t> shell_;
};

} // namespace sudod::logins
