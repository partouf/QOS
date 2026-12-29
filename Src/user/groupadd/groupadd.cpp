// groupadd [-g GID] [-l CLEARANCE] NAME: a new group (the module userenv:
// etc/group), as Linux's; -l links it to a clearance (etc/clearances), which
// its users get at login. Run it with sudo. Exits with 0, 1 if it couldn't be
// done, 2 for wrong arguments.
#include "../accounts/changes.h"

#include "qos/modules/userenv.h"
#include "qos/runtime/format.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace groupadd::detail {

constexpr std::string_view PROGRAM = "groupadd";

struct Options {
	std::string_view name;
	std::uint32_t gid = userenv::NO_ID;
	std::uint32_t clearance = userenv::NO_CLEARANCE;
};

std::optional<Options> options_of(const qos::runtime::Arguments &arguments)
{
	Options options;
	for (std::uint32_t i = 0; i < arguments.size(); ++i) {
		const std::string_view word = arguments[i];
		if (word == "-g" || word == "-l") {
			const auto number = ++i < arguments.size() ? accounts::id_in(arguments[i]) : std::nullopt;
			if (!number) {
				return std::nullopt;
			}
			(word == "-g" ? options.gid : options.clearance) = *number;
		} else if (word.starts_with('-') || !options.name.empty()) {
			return std::nullopt;
		} else {
			options.name = word;
		}
	}
	return options.name.empty() ? std::nullopt : std::optional{options};
}

int run(const Options &options)
{
	if (!accounts::is_done(PROGRAM, options.name, userenv::add_group(options.name, options.gid))) {
		return accounts::FAILED;
	}
	userenv::UserGroup group;
	if (!userenv::find_group(options.name, group)) {
		accounts::report(PROGRAM, options.name, "made, but not found in etc/group");
		return accounts::FAILED;
	}
	qos::runtime::println("groupadd: group {}: gid {}", options.name, group.gid);
	if (options.clearance == userenv::NO_CLEARANCE) {
		return accounts::DONE;
	}
	const auto linked = userenv::link_group(group.gid, options.clearance);
	if (linked == userenv::AccountChange::NOT_ALLOWED || linked == userenv::AccountChange::INVALID) {
		accounts::report(PROGRAM, options.name, fmt::format("not linked to clearance {}: from what etc/clearances requires (3) to 9",
			options.clearance));
		return accounts::FAILED;
	}
	return accounts::is_done(PROGRAM, fmt::format("clearance {}", options.clearance), linked) ? accounts::DONE : accounts::FAILED;
}

} // namespace groupadd::detail

int main()
{
	const auto options = groupadd::detail::options_of(qos::runtime::arguments());
	if (!options) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: groupadd [-g GID] [-l CLEARANCE] NAME");
		return accounts::WRONG_ARGUMENTS;
	}
	return groupadd::detail::run(*options);
}
