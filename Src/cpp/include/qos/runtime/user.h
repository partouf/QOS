#pragma once
// Whose program this is: its uid, gid and further groups, which QKernel keeps
// (given when it was started, never changed while it runs). Names for them:
// qos/modules/userenv.h.
#include <cstdint>
#include <vector>

namespace qos::runtime {

struct User {
	std::uint32_t uid = 0;
	std::uint32_t gid = 0;
	std::vector<std::uint32_t> groups = {};	// besides gid
};

// 0, 0 and no groups on a QKernel of before users (2026-12-30)
User user();
std::uint32_t user_id();
std::uint32_t group_id();

} // namespace qos::runtime
