#include "identities.h"

#include "../accounts/changes.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/programs.h"

#include <algorithm>
#include <vector>

extern "C" char **environ;

namespace sudod::identities::detail {

std::vector<std::uint32_t> present;	// a uid per Presence

qos::runtime::User user_of(const userenv::User &user)
{
	qos::runtime::User identity{user.uid, user.gid, {}};
	for (std::uint32_t i = 1;; ++i) {
		const auto gid = userenv::group_of_user(user.uid, i);
		if (gid == userenv::NO_ID) {
			return identity;
		}
		identity.groups.push_back(gid);
	}
}

std::string variables_for(const std::string &name, const std::string &home, const std::string &shell)
{
	std::string variables;
	for (char **variable = environ; variable != nullptr && *variable != nullptr; ++variable) {
		variables += *variable;
		variables += '\0';
	}
	for (const auto &variable : {"HOME=" + home, "SHELL=" + shell, "USER=" + name, "LOGNAME=" + name}) {	// of two the last counts
		variables += variable;
		variables += '\0';
	}
	return variables;
}

bool is_directory(const std::string &path)
{
	const auto fs_path = qos::runtime::paths::fs_path(path);
	fs::Entry entry{};
	return fs_path.empty() || (fs::status(fs_path, entry) && entry.type == fs::Type::DIRECTORY);
}

} // namespace sudod::identities::detail

namespace sudod::identities {

std::optional<Identity> find(const std::string_view name)
{
	userenv::User user{};
	if (!userenv::find_user(name, user)) {
		return std::nullopt;
	}
	const auto clearance = userenv::login_clearance(user.uid);
	auto shell = accounts::text_of(user.uid, userenv::UserText::SHELL);
	if (clearance == userenv::NO_CLEARANCE || shell.empty()) {
		return std::nullopt;
	}
	const auto home = accounts::text_of(user.uid, userenv::UserText::HOME);
	Identity identity{std::string{name}, detail::user_of(user), clearance, detail::is_directory(home) ? home : "/", shell, {}};
	identity.variables = detail::variables_for(identity.name, home, shell);
	return identity;
}

Presence::Presence(const std::uint32_t uid) : uid_{uid}
{
	detail::present.push_back(uid);
}

Presence::~Presence()
{
	detail::present.erase(std::ranges::find(detail::present, uid_));
	if (std::ranges::contains(detail::present, uid_)) {
		return;	// logged in elsewhere too: whose it is can't be told
	}
	for (std::uint32_t place = 0; place < programs::places(); ++place) {
		programs::Info info{};
		programs::User user{};
		if (programs::info(place, info) && info.state == programs::INFO_RUNNING && programs::user(info.number, user)
			&& user.uid == uid_) {
			static_cast<void>(qos::runtime::end(info.number));
		}
	}
}

} // namespace sudod::identities
