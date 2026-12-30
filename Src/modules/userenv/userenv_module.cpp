// The ring 0 module userenv: environment groups, each with variables and a
// working directory, shared by a program and the programs it starts
// (interface: qos/modules/userenv.h). The groups are in groups.cpp; this
// file checks that the caller is in the group it names (programs::current)
// and that a program joining its parent's group was started by it
// (programs::parent). And the users and groups in etc/ (accounts/).
#include "groups.h"
#include "accounts/account_files.h"
#include "accounts/accounts.h"

#include "qos/modules/userenv.h"
#include "qos/abi/module_api.h"
#include "qos/modules/programs.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace userenv::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	return groups::init() ? 0 : 1;
}

std::uint32_t index_of(const Group group)
{
	return static_cast<std::uint32_t>(group);
}

// Whether the calling program is in group; forgets the ended programs first
bool is_callers(const Group group)
{
	groups::forget_ended();
	return groups::is_member(programs::current(), index_of(group));
}

std::uint32_t copy(const std::string_view text, const std::span<char> buffer)
{
	std::ranges::copy(text.substr(0, buffer.size()), buffer.begin());
	return static_cast<std::uint32_t>(text.size());
}

// find(accounts) -> the user to tell of, nullptr if there is none
template <typename Find>
bool put_user(const std::span<char> out, const Find find)
{
	const auto stored = account_files::load();
	if (!stored || out.size() != sizeof(User)) {
		return false;
	}
	const accounts::Accounts accounts{stored->texts};
	const accounts::UserEntry *const found = find(accounts);
	if (found == nullptr) {
		return false;
	}
	const User user{found->uid, found->gid, stored->required.users};
	std::memcpy(out.data(), &user, sizeof(user));
	return true;
}

template <typename Find>
bool put_group(const std::span<char> out, const Find find)
{
	const auto stored = account_files::load();
	if (!stored || out.size() != sizeof(UserGroup)) {
		return false;
	}
	const accounts::Accounts accounts{stored->texts};
	const accounts::GroupEntry *const found = find(accounts);
	if (found == nullptr) {
		return false;
	}
	const auto linked = accounts.clearance(found->gid);
	const UserGroup group{found->gid, linked ? std::max(*linked, stored->required.clearances) : NO_CLEARANCE,
		stored->required.groups, static_cast<std::uint32_t>(found->members.size())};
	std::memcpy(out.data(), &group, sizeof(group));
	return true;
}

} // namespace userenv::detail

userenv::Group userenv::join(const std::uint32_t parent)
{
	groups::forget_ended();
	const auto program = programs::current();
	if (program == programs::NONE || (parent != programs::NONE && programs::parent(program) != parent)) {
		return Group::NONE;
	}
	return static_cast<Group>(groups::join(program, parent));
}

bool userenv::offer(const std::span<const char> variables, const std::string_view cwd)
{
	groups::forget_ended();
	const auto program = programs::current();
	return program != programs::NONE && groups::offer(program, variables, cwd);
}

bool userenv::is_offered()
{
	return groups::is_offered(programs::current());
}

bool userenv::withdraw()
{
	return groups::withdraw(programs::current());
}

std::uint32_t userenv::get_cwd(const Group group, const std::span<char> buffer)
{
	return detail::is_callers(group) ? groups::copy_cwd(detail::index_of(group), buffer) : FAILED;
}

bool userenv::set_cwd(const Group group, const std::string_view cwd)
{
	return detail::is_callers(group) && groups::set_cwd(detail::index_of(group), cwd);
}

bool userenv::set_var(const Group group, const std::string_view key, const std::string_view value)
{
	return detail::is_callers(group) && groups::set_variable(detail::index_of(group), key, value);
}

bool userenv::unset_var(const Group group, const std::string_view key)
{
	return detail::is_callers(group) && groups::unset_variable(detail::index_of(group), key);
}

bool userenv::set_initial_var(const std::string_view key, const std::string_view value)
{
	return groups::set_initial_variable(key, value);
}

std::uint32_t userenv::get_vars(const Group group, const std::span<char> buffer)
{
	return detail::is_callers(group) ? groups::copy_variables(detail::index_of(group), buffer) : FAILED;
}

bool userenv::user_at(const std::uint32_t index, const std::span<char> out)
{
	return detail::put_user(out, [index](const accounts::Accounts &accounts) { return accounts.user_at(index); });
}

bool userenv::find_user(const std::uint32_t uid, const std::span<char> out)
{
	return detail::put_user(out, [uid](const accounts::Accounts &accounts) { return accounts.user(uid); });
}

bool userenv::find_user(const std::string_view name, const std::span<char> out)
{
	return detail::put_user(out, [name](const accounts::Accounts &accounts) { return accounts.user(name); });
}

bool userenv::group_at(const std::uint32_t index, const std::span<char> out)
{
	return detail::put_group(out, [index](const accounts::Accounts &accounts) { return accounts.group_at(index); });
}

bool userenv::find_group(const std::uint32_t gid, const std::span<char> out)
{
	return detail::put_group(out, [gid](const accounts::Accounts &accounts) { return accounts.group(gid); });
}

bool userenv::find_group(const std::string_view name, const std::span<char> out)
{
	return detail::put_group(out, [name](const accounts::Accounts &accounts) { return accounts.group(name); });
}

std::uint32_t userenv::user_text(const std::uint32_t uid, const UserText which, const std::span<char> buffer)
{
	const auto stored = account_files::load();
	if (!stored) {
		return FAILED;
	}
	const accounts::Accounts accounts{stored->texts};
	const auto *const user = accounts.user(uid);
	if (user == nullptr) {
		return FAILED;
	}
	switch (which) {
	case UserText::NAME: return detail::copy(user->name, buffer);
	case UserText::FULL_NAME: return detail::copy(user->full_name, buffer);
	case UserText::HOME: return detail::copy(user->home, buffer);
	case UserText::SHELL: return detail::copy(user->shell, buffer);
	case UserText::PASSWORD: return detail::copy(user->password, buffer);
	}
	return FAILED;
}

std::uint32_t userenv::group_name(const std::uint32_t gid, const std::span<char> buffer)
{
	const auto stored = account_files::load();
	if (!stored) {
		return FAILED;
	}
	const accounts::Accounts accounts{stored->texts};
	const auto *const group = accounts.group(gid);
	return group != nullptr ? detail::copy(group->name, buffer) : FAILED;
}

std::uint32_t userenv::group_member(const std::uint32_t gid, const std::uint32_t index, const std::span<char> buffer)
{
	const auto stored = account_files::load();
	if (!stored) {
		return FAILED;
	}
	const accounts::Accounts accounts{stored->texts};
	const auto *const group = accounts.group(gid);
	return group != nullptr && index < group->members.size() ? detail::copy(group->members[index], buffer) : FAILED;
}

std::uint32_t userenv::group_of_user(const std::uint32_t uid, const std::uint32_t index)
{
	const auto stored = account_files::load();
	if (!stored) {
		return NO_ID;
	}
	const accounts::Accounts accounts{stored->texts};
	const auto *const user = accounts.user(uid);
	if (user == nullptr) {
		return NO_ID;
	}
	const auto gids = accounts.groups_of(*user);
	return index < gids.size() ? gids[index] : NO_ID;
}

std::uint32_t userenv::login_clearance(const std::uint32_t uid)
{
	const auto stored = account_files::load();
	if (!stored) {
		return NO_CLEARANCE;
	}
	const accounts::Accounts accounts{stored->texts};
	const auto *const user = accounts.user(uid);
	const auto clearance = user != nullptr ? accounts.clearance_at_login(*user) : std::nullopt;
	return clearance ? std::max({*clearance, stored->required.users, stored->required.groups, stored->required.clearances}) : NO_CLEARANCE;
}

userenv::AccountChange userenv::add_user(const std::string_view name, const std::uint32_t uid, const std::uint32_t gid)
{
	return account_files::change(account_files::Order::ADDING,
		[=, homes = account_files::homes()](accounts::Accounts &accounts) { return accounts.add_user(name, uid, gid, homes); });
}

std::uint32_t userenv::homes(const std::span<char> buffer)
{
	return detail::copy(account_files::homes(), buffer);
}

userenv::AccountChange userenv::set_homes(const std::string_view place)
{
	return account_files::set_homes(place);
}

userenv::AccountChange userenv::remove_user(const std::uint32_t uid)
{
	return account_files::change(account_files::Order::REMOVING,
		[=](accounts::Accounts &accounts) { return accounts.remove_user(uid); });
}

userenv::AccountChange userenv::set_user_text(const std::uint32_t uid, const UserText which, const std::string_view text)
{
	return account_files::change(account_files::Order::ADDING,
		[=](accounts::Accounts &accounts) { return accounts.set_user_text(uid, which, text); });
}

userenv::AccountChange userenv::set_user_group(const std::uint32_t uid, const std::uint32_t gid)
{
	return account_files::change(account_files::Order::ADDING,
		[=](accounts::Accounts &accounts) { return accounts.set_user_group(uid, gid); });
}

userenv::AccountChange userenv::add_group(const std::string_view name, const std::uint32_t gid)
{
	return account_files::change(account_files::Order::ADDING,
		[=](accounts::Accounts &accounts) { return accounts.add_group(name, gid); });
}

userenv::AccountChange userenv::remove_group(const std::uint32_t gid)
{
	return account_files::change(account_files::Order::REMOVING,
		[=](accounts::Accounts &accounts) { return accounts.remove_group(gid); });
}

userenv::AccountChange userenv::rename_group(const std::uint32_t gid, const std::string_view name)
{
	return account_files::change(account_files::Order::ADDING,
		[=](accounts::Accounts &accounts) { return accounts.rename_group(gid, name); });
}

userenv::AccountChange userenv::add_member(const std::uint32_t gid, const std::uint32_t uid)
{
	return account_files::change(account_files::Order::ADDING,
		[=](accounts::Accounts &accounts) { return accounts.add_member(gid, uid); });
}

userenv::AccountChange userenv::remove_member(const std::uint32_t gid, const std::uint32_t uid)
{
	return account_files::change(account_files::Order::REMOVING,
		[=](accounts::Accounts &accounts) { return accounts.remove_member(gid, uid); });
}

userenv::AccountChange userenv::link_group(const std::uint32_t gid, const std::uint32_t clearance)
{
	return account_files::set_clearance(gid, clearance);
}

namespace userenv::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<userenv::join>("join"),
	qos::module_api::export_function<userenv::offer>("offer"),
	qos::module_api::export_function<userenv::is_offered>("is_offered"),
	qos::module_api::export_function<userenv::withdraw>("withdraw"),
	qos::module_api::export_function<userenv::get_cwd>("get_cwd"),
	qos::module_api::export_function<userenv::set_cwd>("set_cwd"),
	qos::module_api::export_function<userenv::set_var>("set_var"),
	qos::module_api::export_function<userenv::unset_var>("unset_var"),
	qos::module_api::export_function<userenv::get_vars>("get_vars"),
	qos::module_api::export_function<userenv::set_initial_var>("set_initial_var", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(userenv::user_at)>("user_at"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(userenv::find_user)>("find_user"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::span<char>)>(userenv::find_user)>("find_user"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(userenv::group_at)>("group_at"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(userenv::find_group)>("find_group"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::span<char>)>(userenv::find_group)>("find_group"),
	qos::module_api::export_function<userenv::user_text>("user_text"),
	qos::module_api::export_function<userenv::group_name>("group_name"),
	qos::module_api::export_function<userenv::group_member>("group_member"),
	qos::module_api::export_function<userenv::group_of_user>("group_of_user"),
	qos::module_api::export_function<userenv::login_clearance>("login_clearance"),
	qos::module_api::export_function<userenv::homes>("homes"),
	qos::module_api::export_function<userenv::set_homes>("set_homes"),
	qos::module_api::export_function<userenv::add_user>("add_user"),
	qos::module_api::export_function<userenv::remove_user>("remove_user"),
	qos::module_api::export_function<userenv::set_user_text>("set_user_text"),
	qos::module_api::export_function<userenv::set_user_group>("set_user_group"),
	qos::module_api::export_function<userenv::add_group>("add_group"),
	qos::module_api::export_function<userenv::remove_group>("remove_group"),
	qos::module_api::export_function<userenv::rename_group>("rename_group"),
	qos::module_api::export_function<userenv::add_member>("add_member"),
	qos::module_api::export_function<userenv::remove_member>("remove_member"),
	qos::module_api::export_function<userenv::link_group>("link_group"),
};

} // namespace userenv::detail

QOS_MODULE("userenv", userenv::detail::EXPORTS, userenv::detail::init);
