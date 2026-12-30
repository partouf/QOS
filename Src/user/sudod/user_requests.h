#pragma once
// What sudod changes about users (protocol.h: PASSWORD, KEY, SSH_KEYS,
// ALLOW). A password or keys: for an administrator (clearance 3 or lower), or for the
// user itself, who also gives its current password: a uid alone isn't
// enough, since every program has uid 0 until someone logs in. What a key
// may grant (its line in etc/sudo_allow): only for an administrator, and
// never more than its own clearance.
#include "protocol.h"

#include <cstdint>
#include <optional>
#include <string>

namespace sudod::user_requests {

struct Caller {
	std::uint32_t clearance;
	std::optional<std::uint32_t> uid;	// nothing: it has ended
};

Caller caller(std::uint32_t program, std::uint32_t clearance);

// Why it wasn't done; empty if it was
std::string carry_out(const Caller &caller, const sudo::protocol::Frame &frame);

} // namespace sudod::user_requests
