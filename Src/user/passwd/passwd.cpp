// passwd [--stdin] NAME: gives the user NAME a password (its hash in
// etc/passwd, the module userenv). Asks for it twice, unseen; run it without
// sudo: sudo passes keys on through a pipe, where they would show. It has
// sudo store the hash (which asks its own passphrase), unless it has
// clearance 3 or lower itself. --stdin: the password is the first line of
// the input. passwd --store NAME HASH is what it has sudo run. Exits with 0,
// 1 if it isn't changed, 2 for wrong arguments.
#include "password_hash.h"

#include "../accounts/changes.h"
#include "../sudo/passphrase.h"

#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace passwd::detail {

constexpr std::string_view PROGRAM = "passwd";
constexpr std::string_view SUDO = "sbin/sudo";
constexpr std::uint32_t REST = 50;	// ms, while sudo runs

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
	if (!hash.starts_with(password_hash::START)) {
		return usage();
	}
	if (!accounts::is_done(PROGRAM, name, userenv::set_user_text(user.uid, userenv::UserText::PASSWORD, hash))) {
		return accounts::FAILED;
	}
	qos::runtime::println("passwd: the password of {} is changed", name);
	return accounts::DONE;
}

int store_with_sudo(const std::string_view name, const std::string_view hash)
{
	const auto self = "/" + std::string{qos::runtime::program_name()};
	const std::array<std::string_view, 4> arguments{self, "--store", name, hash};
	const auto started = qos::runtime::run(SUDO, arguments, qos::run::Sharing::ALLOWED);
	if (!started) {
		accounts::report(PROGRAM, "/sbin/sudo", qos::runtime::describe(started.error()));
		return accounts::FAILED;
	}
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(REST);
		now = qos::runtime::status(*started);
	}
	return now.status == qos::run::Status::ENDED && now.exit_code == 0 ? accounts::DONE : accounts::FAILED;
}

std::optional<std::string> new_password(const std::string_view name)
{
	std::string left_over;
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
	auto password = new_password(name);
	if (!password) {
		return accounts::FAILED;
	}
	const auto hash = password_hash::make(*password);
	sudo::passphrase::forget(*password);
	if (!hash) {
		accounts::report(PROGRAM, name, "no randomness or no memory, not changed");
		return accounts::FAILED;
	}
	return can_store() ? store(name, *hash) : store_with_sudo(name, *hash);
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
