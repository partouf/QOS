#include "home.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"

#include <cstddef>

namespace accounts {

std::string make_directories(const std::string &wanted)
{
	const auto path = qos::runtime::paths::fs_path(wanted);
	auto end = path.find('/');
	if (const auto first = path.substr(0, end); !fs::exists(first)) {
		return "there is no /" + first;
	}
	while (end != std::string::npos) {
		end = path.find('/', end + 1);
		const auto part = path.substr(0, end);
		if (!fs::exists(part) && !fs::make_directory(part)) {
			return "/" + part + " couldn't be made";
		}
	}
	return {};
}

std::string make_home(const std::string &home, const userenv::User &user)
{
	const auto path = qos::runtime::paths::fs_path(home);
	if (fs::exists(path)) {
		return {};	// maybe another's: it stays that way
	}
	if (auto why = make_directories(home); !why.empty()) {
		return why;
	}
	const auto given = fs::set_ownership(path, {fs::AS_IT_IS, user.uid, user.gid});
	return given == fs::OwnershipResult::DONE || given == fs::OwnershipResult::NOT_KEPT ? std::string{} : "made, but it couldn't be given to the user";
}

} // namespace accounts
