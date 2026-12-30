// chown [-R] [-h] [USER][:[GROUP]] FILE...: whose each file is, on ext4. USER
// and GROUP by name or number; "USER:" is with the user's default group,
// ":GROUP" the group only. -R: a directory with everything in it, links
// themselves, not what they lead to. -h: a link itself also when it is named.
// Giving files away takes clearance 3 or lower (sudo); an owner may change the
// group to one of their own (fs::set_ownership). FAT and the QOS volume keep no
// owners: accepted, nothing changed, as libposix's chown.
// Exits with 0, 1 if one wasn't changed, 2 for wrong arguments.
#include "../accounts/changes.h"
#include "../filetools/command.h"
#include "../filetools/refusal.h"

#include "qos/modules/fs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/format.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chown_program::detail {

constexpr std::string_view PROGRAM = "chown";

struct Owner {
	std::uint32_t user = fs::AS_IT_IS;
	std::uint32_t group = fs::AS_IT_IS;
};

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(),
		"usage: chown [-R] [-h] USER[:[GROUP]] FILE...  (names or numbers; :GROUP for the group only)\n");
	return accounts::WRONG_ARGUMENTS;
}

// The owner text names; nothing, reported, if there is no such user or
// group. A number needs none: a disk's files may be another machine's users'
std::optional<Owner> owner_in(const std::string_view text)
{
	Owner owner;
	const auto colon = text.find(':');
	const auto user_text = text.substr(0, colon);
	if (!user_text.empty()) {
		userenv::User user{};
		const auto number = accounts::id_in(user_text);
		const bool is_known = userenv::find_user(user_text, user) || (number && userenv::find_user(*number, user));
		if (!is_known && !number) {
			accounts::report(PROGRAM, user_text, "no such user");
			return std::nullopt;
		}
		owner.user = is_known ? user.uid : *number;
		if (colon == text.size() - 1) {
			if (!is_known) {
				accounts::report(PROGRAM, user_text, "no such user, so no default group");
				return std::nullopt;
			}
			owner.group = user.gid;
		}
	}
	if (const auto group_text = colon == std::string_view::npos ? std::string_view{} : text.substr(colon + 1); !group_text.empty()) {
		auto group = accounts::group_in(group_text);
		if (!group) {
			group = accounts::id_in(group_text);
		}
		if (!group) {
			accounts::report(PROGRAM, group_text, "no such group");
			return std::nullopt;
		}
		owner.group = *group;
	}
	return owner;
}

// Where path leads if it is a link, else path; nothing if the links go round
std::optional<std::string> followed(std::string path)
{
	constexpr int MOST_LINKS = 8;	// as libposix
	for (int links = 0; links <= MOST_LINKS; ++links) {
		const auto entry = filetools::status_of(path);
		if (!entry || entry->type != fs::Type::LINK) {
			return path;
		}
		std::string target(entry->size, '\0');
		if (fs::target(path, target) != target.size()) {
			return path;
		}
		path = qos::runtime::paths::fs_path(target.starts_with('/') ? target
			: fmt::format("/{}/{}", filetools::directory_of(path), target));
	}
	return std::nullopt;
}

bool change(const std::string_view shown_as, const std::string &path, const Owner &owner)
{
	std::string why;
	switch (fs::set_ownership(path, {fs::AS_IT_IS, owner.user, owner.group})) {
	case fs::OwnershipResult::DONE:
	case fs::OwnershipResult::NOT_KEPT: return true;
	case fs::OwnershipResult::NOT_FOUND: why = filetools::why_not_found(path); break;
	case fs::OwnershipResult::NOT_THE_CALLERS: why = "only its owner may, and only to one of their groups (or sudo)"; break;
	case fs::OwnershipResult::FAILED: why = "refused by fs (a read-only volume, or the disk)"; break;
	}
	filetools::report(PROGRAM, shown_as, why);
	return false;
}

// What is in the directory first: the program may lose the right to look
// into it with the directory itself
bool change_tree(const std::string_view shown_as, const std::string &path, const Owner &owner)
{
	bool all_changed = true;
	const auto entry = filetools::status_of(path);
	if (entry && entry->type == fs::Type::DIRECTORY) {
		if (qos::runtime::paths::access(path, fs::MAY_READ | fs::MAY_EXECUTE) == fs::AccessResult::REFUSED) {
			filetools::report(PROGRAM, shown_as, "what is in it stays as it is: not allowed to look there");
			all_changed = false;
		}
		std::vector<std::string> names;
		fs::Entry inside;
		std::string name;
		for (std::uint32_t index = 0; fs::entry(path, index, inside, name); ++index) {
			names.push_back(name);
		}
		for (const auto &each : names) {
			const auto inner = filetools::path_in(path, each);
			all_changed = change_tree(filetools::shown(inner), inner, owner) && all_changed;
		}
	}
	return change(shown_as, path, owner) && all_changed;
}

} // namespace chown_program::detail

int main()
{
	namespace detail = chown_program::detail;
	const auto command = filetools::command("Rh");
	if (!command || command->operands.size() < 2 || command->operands[0].empty() || command->operands[0] == ":") {
		return detail::usage();
	}
	const auto owner = detail::owner_in(command->operands[0]);
	if (!owner) {
		return accounts::FAILED;
	}
	bool all_changed = true;
	for (std::size_t i = 1; i < command->operands.size(); ++i) {
		const auto given = command->operands[i];
		const auto path = qos::runtime::paths::fs_path(given);
		if (command->has('R')) {
			all_changed = detail::change_tree(given, path, *owner) && all_changed;
			continue;
		}
		const auto place = command->has('h') ? std::optional{path} : detail::followed(path);
		if (!place) {
			filetools::report(detail::PROGRAM, given, "links that go round");
		}
		all_changed = place && detail::change(given, *place, *owner) && all_changed;
	}
	return all_changed ? accounts::DONE : accounts::FAILED;
}
