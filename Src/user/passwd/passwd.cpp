// passwd [--stdin] NAME: gives the user NAME a password (its hash in
// etc/passwd, the module userenv). Your own: asks the current one and the new
// one twice, unseen, and sbin/sudod changes it. Someone else's, or a first
// one: has sudo store the hash (which asks its own passphrase), unless this
// program has clearance 3 or lower itself. Run it without sudo: sudo passes
// keys on through a pipe, where they would show. --stdin: the passwords are
// lines of the input. passwd --store NAME HASH is what it has sudo run.
// Exits with 0, 1 if it isn't changed, 2 for wrong arguments.
#include "../accounts/changes.h"
#include "../accounts/password_hash.h"
#include "../accounts/through_sudo.h"
#include "../sudod/client.h"
#include "../sudo/passphrase.h"

#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/user.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace passwd::detail {

constexpr std::string_view PROGRAM = "passwd";

int usage()
{
	qos::runtime::println(qos::runtime::stream::err(), "usage: passwd [--stdin] NAME");
	return accounts::WRONG_ARGUMENTS;
}

bool can_store()
{
	return qos::runtime::clearance() <= programs::CLEARANCE_PRIVILEGED_USERS;
}

int store(const std::string_view name, const std::string_view hash)
{
	userenv::User user;
	if (!userenv::find_user(name, user)) {
		accounts::report(PROGRAM, name, "no such user");
		return accounts::FAILED;
	}
	if (!hash.starts_with(accounts::password_hash::START)) {
		return usage();
	}
	if (!accounts::is_done(PROGRAM, name, userenv::set_user_text(user.uid, userenv::UserText::PASSWORD, hash))) {
		return accounts::FAILED;
	}
	qos::runtime::println("passwd: the password of {} is changed", name);
	return accounts::DONE;
}

// Whether sudod changes it for this program, which it does for the user
// itself, once there is a password to prove it with
bool is_own(const userenv::User &user)
{
	return !can_store() && user.uid == qos::runtime::user_id() && accounts::has_password(user.uid);
}

int change_own(const std::string_view name, std::string &current, std::string &password)
{
	const auto why = sudod::client::ask(sudo::protocol::Kind::PASSWORD, {std::string{name}, current, password});
	sudo::passphrase::forget(current);
	sudo::passphrase::forget(password);
	if (why) {
		accounts::report(PROGRAM, name, *why);
		return accounts::FAILED;
	}
	qos::runtime::println("passwd: the password of {} is changed", name);
	return accounts::DONE;
}

std::optional<std::string> new_password(const std::string_view name, std::string &left_over)
{
	auto password = sudo::passphrase::ask("passwd: new password for " + std::string{name} + ": ", left_over);
	if (password && sudo::passphrase::is_terminal()) {
		auto second = sudo::passphrase::ask("passwd: again: ", left_over);
		const bool is_same = second && *second == *password;
		if (second) {
			sudo::passphrase::forget(*second);
		}
		if (!is_same) {
			accounts::report(PROGRAM, name, "the two weren't the same, not changed");
			sudo::passphrase::forget(*password);
			return std::nullopt;
		}
	}
	sudo::passphrase::forget(left_over);
	if (password && password->empty()) {
		accounts::report(PROGRAM, name, "an empty password, not changed");
		return std::nullopt;
	}
	return password;
}

int change(const std::string_view name)
{
	userenv::User user;
	if (!userenv::find_user(name, user)) {
		accounts::report(PROGRAM, name, "no such user");
		return accounts::FAILED;
	}
	std::string left_over;
	std::optional<std::string> current;
	const bool own = is_own(user);
	if (own && !(current = sudo::passphrase::ask("passwd: current password of " + std::string{name} + ": ", left_over))) {
		return accounts::FAILED;
	}
	auto password = new_password(name, left_over);
	if (!password) {
		return accounts::FAILED;
	}
	if (own) {
		return change_own(name, *current, *password);
	}
	const auto hash = accounts::password_hash::make(*password);
	sudo::passphrase::forget(*password);
	if (!hash) {
		accounts::report(PROGRAM, name, "no randomness or no memory, not changed");
		return accounts::FAILED;
	}
	if (can_store()) {
		return store(name, *hash);
	}
	const std::array<std::string_view, 3> arguments{"--store", name, *hash};
	return accounts::through_sudo(PROGRAM, arguments) ? accounts::DONE : accounts::FAILED;
}

} // namespace passwd::detail

int main()
{
	namespace detail = passwd::detail;
	const auto &arguments = qos::runtime::arguments();
	if (arguments.size() == 3 && arguments[0] == "--store") {
		return detail::store(arguments[1], arguments[2]);
	}
	const bool from_input = arguments.size() == 2 && arguments[0] == "--stdin";
	if ((arguments.size() != 1 && !from_input) || arguments[arguments.size() - 1].starts_with('-')) {
		return detail::usage();
	}
	if (!from_input && !sudo::passphrase::is_terminal()) {
		accounts::report(detail::PROGRAM, "not a terminal", "what you type would show. Run it without sudo (it asks sudo itself), or with --stdin");
		return accounts::FAILED;
	}
	return detail::change(arguments[arguments.size() - 1]);
}
