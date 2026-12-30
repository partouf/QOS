#pragma once
// A user logged in on one of the machine's terminals: the password checked,
// the user's shell started there with the user's uid, groups and clearance
// (userenv::login_clearance) and an environment of its own.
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

	// Why not, for the caller (a wrong name and a wrong password alike);
	// empty if the shell runs, log then a line about it. payload: a LOGIN's,
	// or a FIRST_LOGIN's
	std::string start(std::uint32_t caller, sudo::protocol::Kind kind, const std::string &payload, std::string &log);

	std::uint32_t clearance() const { return clearance_; }

	// The shell's, once it ended. With the user's last shell everything it
	// left running ends too
	std::optional<std::uint32_t> exit_code();

private:
	void end_left_behind();

	std::uint32_t uid_ = 0;
	std::uint32_t clearance_ = 0;
	std::optional<std::uint32_t> shell_;
};

} // namespace sudod::logins
