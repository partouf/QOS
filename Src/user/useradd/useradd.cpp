// useradd [-u UID] [-g GROUP] [-G GROUP[,GROUP...]] [-c FULL_NAME] [-d HOME]
// [-s SHELL] [-m] NAME: a new user (the module userenv: etc/passwd,
// etc/group), as Linux's. Without -g with a group of its own, named NAME; -G:
// more groups it is in; GROUP a name or a gid. -m makes its home directory
// (NAME in the directory useradd -D shows, unless -d says otherwise). Without a password until
// passwd gives it one. Run it with sudo. Exits with 0, 1 if something
// couldn't be done (what was done before that stays, and is said), 2 for
// wrong arguments.
//
// useradd -D [-b DIRECTORY]: where new users' homes are made (etc/homes.conf,
// userenv::homes); -b sets it, made if it isn't there. Users there are keep
// their homes.
#include "../accounts/changes.h"
#include "../accounts/home.h"

#include "qos/modules/fs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/format.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace useradd::detail {

constexpr std::string_view PROGRAM = "useradd";

struct Options {
	std::string_view name;
	std::uint32_t uid = userenv::NO_ID;
	std::optional<std::string_view> group;
	std::vector<std::string_view> more_groups;
	std::optional<std::string_view> full_name;
	std::optional<std::string_view> home;
	std::optional<std::string_view> shell;
	bool makes_home = false;
};

std::optional<Options> options_of(const qos::runtime::Arguments &arguments)
{
	Options options;
	for (std::uint32_t i = 0; i < arguments.size(); ++i) {
		const std::string_view word = arguments[i];
		if (!word.starts_with('-')) {
			if (!options.name.empty()) {
				return std::nullopt;
			}
			options.name = word;
			continue;
		}
		if (word == "-m") {
			options.makes_home = true;
			continue;
		}
		if (++i >= arguments.size()) {
			return std::nullopt;
		}
		const std::string_view value = arguments[i];
		if (word == "-u") {
			const auto uid = accounts::id_in(value);
			if (!uid) {
				return std::nullopt;
			}
			options.uid = *uid;
		} else if (word == "-g") {
			options.group = value;
		} else if (word == "-G") {
			for (std::size_t at = 0; at <= value.size();) {
				const auto end = std::min(value.find(',', at), value.size());
				options.more_groups.push_back(value.substr(at, end - at));
				at = end + 1;
			}
		} else if (word == "-c") {
			options.full_name = value;
		} else if (word == "-d") {
			options.home = value;
		} else if (word == "-s") {
			options.shell = value;
		} else {
			return std::nullopt;
		}
	}
	return options.name.empty() ? std::nullopt : std::optional{options};
}

std::optional<std::uint32_t> group_or_report(const std::string_view given)
{
	const auto gid = accounts::group_in(given);
	if (!gid) {
		accounts::report(PROGRAM, given, "no such group");
	}
	return gid;
}

int run(const Options &options)
{
	std::uint32_t gid = userenv::NO_ID;
	if (options.group) {
		const auto given = group_or_report(*options.group);
		if (!given) {
			return accounts::FAILED;
		}
		gid = *given;
	}
	std::vector<std::uint32_t> more;
	for (const auto group : options.more_groups) {
		const auto given = group_or_report(group);
		if (!given) {
			return accounts::FAILED;
		}
		if (*given == 0) {	// before the user is made
			accounts::report(PROGRAM, group, accounts::describe(userenv::AccountChange::ONLY_ROOT));
			return accounts::FAILED;
		}
		more.push_back(*given);
	}
	userenv::User user;
	if (!accounts::is_done(PROGRAM, options.name, userenv::add_user(options.name, options.uid, gid))) {
		return accounts::FAILED;
	}
	if (!userenv::find_user(options.name, user)) {
		accounts::report(PROGRAM, options.name, "made, but not found in etc/passwd");
		return accounts::FAILED;
	}
	bool all_done = true;
	for (const auto group : more) {
		all_done = accounts::is_done(PROGRAM, fmt::format("group {}", group), userenv::add_member(group, user.uid)) && all_done;
	}
	const auto set = [&](const userenv::UserText which, const std::optional<std::string_view> &text) {
		if (text) {
			all_done = accounts::is_done(PROGRAM, *text, userenv::set_user_text(user.uid, which, *text)) && all_done;
		}
	};
	set(userenv::UserText::FULL_NAME, options.full_name);
	set(userenv::UserText::HOME, options.home);
	set(userenv::UserText::SHELL, options.shell);
	if (options.makes_home) {
		const auto home = accounts::text_of(user.uid, userenv::UserText::HOME);
		if (const auto why = accounts::make_home(home, user); !why.empty()) {
			accounts::report(PROGRAM, home, why);
			all_done = false;
		}
	}
	qos::runtime::println("useradd: user {}: uid {}, gid {}{}", options.name, user.uid, user.gid,
		all_done ? "" : ", but not all of the rest was done");
	return all_done ? accounts::DONE : accounts::FAILED;
}

// useradd -D ...; arguments: what follows it
int show_or_set_homes(const qos::runtime::Arguments &arguments)
{
	if (arguments.size() == 3 && std::string_view{arguments[1]} == "-b") {
		std::string place{arguments[2]};
		while (place.size() > 1 && place.ends_with('/')) {
			place.pop_back();
		}
		const auto volume = place.substr(0, place.find('/', 1));
		if (!fs::exists(qos::runtime::paths::fs_path(volume))) {	// mistyped, or not mounted
			accounts::report(PROGRAM, place, "not set: there is no " + volume);
			return accounts::FAILED;
		}
		const auto set = userenv::set_homes(place);
		if (!accounts::is_done(PROGRAM, place, set)) {
			return accounts::FAILED;
		}
		if (const auto why = accounts::make_directories(place); !why.empty()) {
			accounts::report(PROGRAM, place, "set, but " + why);
			return accounts::FAILED;
		}
	} else if (arguments.size() != 1) {
		return accounts::WRONG_ARGUMENTS;
	}
	std::string homes(userenv::homes({}), '\0');
	userenv::homes(homes);
	qos::runtime::println("HOME={}", homes);
	return accounts::DONE;
}

} // namespace useradd::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	const bool is_about_homes = arguments.size() > 0 && std::string_view{arguments[0]} == "-D";
	const auto options = is_about_homes ? std::nullopt : useradd::detail::options_of(arguments);
	const int code = is_about_homes ? useradd::detail::show_or_set_homes(arguments)
		: options ? useradd::detail::run(*options) : accounts::WRONG_ARGUMENTS;
	if (code == accounts::WRONG_ARGUMENTS) {
		qos::runtime::println(qos::runtime::stream::err(),
			"usage: useradd [-u UID] [-g GROUP] [-G GROUP,...] [-c FULL_NAME] [-d HOME] [-s SHELL] [-m] NAME  (-m: make its home)\n"
			"       useradd -D [-b DIRECTORY]  (where new homes are made)");
	}
	return code;
}
