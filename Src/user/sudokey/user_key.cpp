#include "user_key.h"
#include "new_passphrase.h"
#include "openssh_key.h"

#include "../accounts/changes.h"
#include "../accounts/through_sudo.h"
#include "../sudo/key_file.h"
#include "../sudo/passphrase.h"
#include "../sudod/client.h"

#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/print.h"
#include "qos/runtime/user.h"

#include <libssh/libssh.h>

#include <array>
#include <string>
#include <string_view>

namespace sudokey::user_key::detail {

constexpr std::string_view PROGRAM = "sudokey";

bool is_administrator()
{
	return qos::runtime::clearance() <= programs::CLEARANCE_PRIVILEGED_USERS;
}

int ask_sudod(const std::string_view name, const sudo::protocol::Kind kind, const std::vector<std::string> &words)
{
	if (const auto why = sudod::client::ask(kind, words)) {
		accounts::report(PROGRAM, name, *why);
		return accounts::FAILED;
	}
	return accounts::DONE;
}

// The key there, unlocked with its passphrase
ssh_key present_key(const std::string &text, std::string &left_over)
{
	auto passphrase = sudo::passphrase::ask("sudokey: current passphrase of the key: ", left_over);
	if (!passphrase) {
		return nullptr;
	}
	const auto key = sudo::key_file::unlock(text, *passphrase);
	sudo::passphrase::forget(*passphrase);
	if (key == nullptr) {
		qos::runtime::println(qos::runtime::stream::err(), "sudokey: wrong passphrase");
	}
	return key;
}

int make_or_change(const std::string &name, const bool wants_new)
{
	userenv::User user{};
	if (!userenv::find_user(name, user)) {
		accounts::report(PROGRAM, name, "no such user");
		return accounts::FAILED;
	}
	const auto path = sudo::key_file::users_path(name);
	const auto present = wants_new ? std::nullopt : sudo::key_file::read(path);
	std::string left_over;
	ssh_key key = nullptr;
	if (present) {
		key = present_key(*present, left_over);
	} else if (ssh_pki_generate_key(SSH_KEYTYPE_ED25519, nullptr, &key) != SSH_OK) {
		qos::runtime::println(qos::runtime::stream::err(), "sudokey: can't make a key");
	}
	if (key == nullptr) {
		return accounts::FAILED;
	}
	auto passphrase = new_passphrase::ask(left_over);
	const auto text = passphrase ? openssh_key::encrypted(key, *passphrase, openssh_key::ROUNDS) : std::nullopt;
	ssh_key_free(key);
	if (passphrase) {
		sudo::passphrase::forget(*passphrase);
	}
	if (!text) {
		return accounts::FAILED;
	}
	int code = accounts::FAILED;
	if (is_administrator()) {
		code = ask_sudod(name, sudo::protocol::Kind::KEY, {name, {}, *text});
	} else if (user.uid == qos::runtime::user_id() && accounts::has_password(user.uid)) {
		auto password = sudo::passphrase::ask("sudokey: password of " + name + ": ", left_over);
		if (!password) {
			return accounts::FAILED;
		}
		code = ask_sudod(name, sudo::protocol::Kind::KEY, {name, *password, *text});
		sudo::passphrase::forget(*password);
	} else {
		const std::array<std::string_view, 3> arguments{"--put", name, *text};
		code = accounts::through_sudo(PROGRAM, arguments) ? accounts::DONE : accounts::FAILED;
	}
	if (code == accounts::DONE) {
		qos::runtime::println("sudokey: {}: {}", path, present ? "its passphrase is changed" : "a new key");
		if (!present) {
			qos::runtime::println("sudo doesn't take it yet: sudo -k {} sudokey --allow {} {}", sudo::key_file::DEFAULT_PATH, name, programs::CLEARANCE_PRIVILEGED_USERS);
		}
	}
	return code;
}

} // namespace sudokey::user_key::detail

namespace sudokey::user_key {

std::optional<int> run(const qos::runtime::Arguments &arguments)
{
	if (arguments.size() < 2 || arguments.size() > 3) {
		return std::nullopt;
	}
	const std::string name{arguments[1]};
	if (arguments[0] == "-u" && (arguments.size() == 2 || arguments[2] == "-n")) {
		return detail::make_or_change(name, arguments.size() == 3);
	}
	if (arguments.size() != 3) {
		return std::nullopt;
	}
	const std::string value{arguments[2]};
	if (arguments[0] == "--put") {
		return detail::ask_sudod(name, sudo::protocol::Kind::KEY, {name, {}, value});
	}
	if (arguments[0] == "--allow") {
		return detail::ask_sudod(name, sudo::protocol::Kind::ALLOW, {name, value});
	}
	return std::nullopt;
}

} // namespace sudokey::user_key
