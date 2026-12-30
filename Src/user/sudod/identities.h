#pragma once
// A user as whom sudod starts programs, once it is proven who it is
#include "qos/runtime/user.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sudod::identities {

struct Identity {
	std::string name;
	qos::runtime::User user;
	std::uint32_t clearance;
	std::string directory;	// its home; "/" if that isn't there
	std::string shell;
	std::string variables;	// "key=value\0" ...: sudod's own with HOME, SHELL, USER and LOGNAME
};

// Nothing for one nobody logs in as (userenv::login_clearance), or without a shell
std::optional<Identity> find(std::string_view name);

// The user has something of a login's running. With the last of these, for
// its uid, everything it left running ends
class Presence {
public:
	explicit Presence(std::uint32_t uid);
	~Presence();
	Presence(const Presence &) = delete;
	Presence &operator=(const Presence &) = delete;

private:
	std::uint32_t uid_;
};

} // namespace sudod::identities
