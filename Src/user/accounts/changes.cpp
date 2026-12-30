#include "changes.h"
#include "password_hash.h"

#include "qos/modules/programs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <charconv>
#include <system_error>

namespace accounts {

void report(const std::string_view program, const std::string_view what, const std::string_view why)
{
	qos::runtime::println(qos::runtime::stream::err(), "{}: {}: {}", program, what, why);
}

std::string describe(const userenv::AccountChange change)
{
	using userenv::AccountChange;
	switch (change) {
	case AccountChange::DONE: return "done";
	case AccountChange::NO_SUCH_USER: return "no such user";
	case AccountChange::NO_SUCH_GROUP: return "no such group";
	case AccountChange::EXISTS: return "the name or the number is in use";
	case AccountChange::INVALID:
		return "not valid (names: letters, digits, '_', '-' and '.', a letter or '_' first; paths start with '/'; no ':')";
	case AccountChange::NOT_ALLOWED:
		if (const auto clearance = qos::runtime::clearance(); clearance > programs::CLEARANCE_PRIVILEGED_USERS) {
			return fmt::format("requires clearance {}, this program has clearance {}: use sudo",
				programs::CLEARANCE_PRIVILEGED_USERS, clearance);
		}
		return "one of etc/passwd, etc/group and etc/clearances requires a lower clearance";
	case AccountChange::IN_USE: return "in use";
	case AccountChange::NO_ID_LEFT: return "no number left";
	case AccountChange::BUSY: return "another change is being made, try again";
	case AccountChange::ONLY_ROOT: return "only root can be in the group with gid 0";
	case AccountChange::NOT_WRITTEN: return "etc/ couldn't be written (is it full?)";
	}
	return "refused";
}

bool is_done(const std::string_view program, const std::string_view what, const userenv::AccountChange change)
{
	if (change == userenv::AccountChange::DONE) {
		return true;
	}
	report(program, what, describe(change));
	return false;
}

std::optional<std::uint32_t> id_in(const std::string_view text)
{
	std::uint32_t id{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
	return error == std::errc{} && end == text.data() + text.size() && id != userenv::NO_ID ? std::optional{id} : std::nullopt;
}

std::optional<std::uint32_t> group_in(const std::string_view text)
{
	userenv::UserGroup group;
	if (userenv::find_group(text, group)) {
		return group.gid;
	}
	const auto gid = id_in(text);
	return gid && userenv::find_group(*gid, group) ? gid : std::nullopt;
}

std::string text_of(const std::uint32_t uid, const userenv::UserText which)
{
	std::string text(userenv::user_text(uid, which, {}), '\0');
	userenv::user_text(uid, which, text);
	return text;
}

bool has_password(const std::uint32_t uid)
{
	return text_of(uid, userenv::UserText::PASSWORD).starts_with(password_hash::START);
}

} // namespace accounts
