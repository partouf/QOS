#include "user_requests.h"
#include "allowed_lines.h"
#include "users_files.h"

#include "../accounts/changes.h"
#include "../accounts/password_hash.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/print.h"

#include <libssh/libssh.h>

#include <algorithm>
#include <string_view>
#include <vector>

namespace sudod::user_requests::detail {

constexpr std::string_view ALLOWED_KEYS = "etc/sudo_allow";
constexpr std::string_view NEW_ALLOWED_KEYS = "etc/sudo.new";

bool is_administrator(const Caller &caller)
{
	return caller.clearance <= programs::CLEARANCE_PRIVILEGED_USERS;
}

std::string why_not_changed_by(const Caller &caller, const userenv::User &user, const std::string &name,
	const std::string_view current_password)
{
	if (is_administrator(caller)) {
		return {};
	}
	if (caller.uid != user.uid) {
		return "requires clearance 3, or being " + name;
	}
	const auto stored = accounts::text_of(user.uid, userenv::UserText::PASSWORD);
	if (!stored.starts_with(accounts::password_hash::START)) {
		return name + " has no password yet: requires clearance 3";
	}
	return accounts::password_hash::fits(current_password, stored) ? std::string{} : "wrong password";
}

// "ssh-ed25519 AAAA...", the public half in a private key file; empty if
// it isn't one
std::string public_key_in(const std::string_view path)
{
	ssh_key key = nullptr;
	if (ssh_pki_import_pubkey_file(("/" + std::string{path}).c_str(), &key) != SSH_OK) {
		return {};
	}
	char *base64 = nullptr;
	std::string text;
	if (ssh_pki_export_pubkey_base64(key, &base64) == SSH_OK) {
		text = std::string{ssh_key_type_to_char(ssh_key_type(key))} + ' ' + base64;
		ssh_string_free_char(base64);
	}
	ssh_key_free(key);
	return text;
}

bool is_encrypted(const std::string &key_text)
{
	ssh_key key = nullptr;
	const bool opens = ssh_pki_import_privkey_base64(key_text.c_str(), nullptr, nullptr, nullptr, &key) == SSH_OK;
	ssh_key_free(key);
	return !opens;
}

// etc/sudo_allow's text, empty if there is none; nothing if sudod may not go by it
std::optional<std::string> allowances()
{
	if (!fs::exists(ALLOWED_KEYS)) {
		return std::string{};
	}
	if (!users_files::is_ours(ALLOWED_KEYS)) {
		return std::nullopt;
	}
	std::string text(fs::size(ALLOWED_KEYS), '\0');
	return fs::read(ALLOWED_KEYS, 0, text) == text.size() ? std::optional{text} : std::nullopt;
}

bool replace_allowances(const std::string_view text)
{
	return users_files::write_new(NEW_ALLOWED_KEYS, text) && fs::rename(NEW_ALLOWED_KEYS, ALLOWED_KEYS);
}

std::string change_password(const Caller &caller, const userenv::User &user, const std::vector<std::string> &words)
{
	if (const auto why = why_not_changed_by(caller, user, words[0], words[1]); !why.empty()) {
		return why;
	}
	if (words[2].empty()) {
		return "an empty password";
	}
	const auto hash = accounts::password_hash::make(words[2]);
	if (!hash) {
		return "no randomness or no memory";
	}
	const auto change = userenv::set_user_text(user.uid, userenv::UserText::PASSWORD, *hash);
	return change == userenv::AccountChange::DONE ? std::string{} : accounts::describe(change);
}

std::string change_key(const Caller &caller, const userenv::User &user, const std::vector<std::string> &words)
{
	const auto &name = words[0];
	const auto &text = words[2];
	if (const auto why = why_not_changed_by(caller, user, name, words[1]); !why.empty()) {
		return why;
	}
	if (name.size() > users_files::MOST_NAME) {
		return "a name of more than 8 characters has no place for a key (/users/NAME.key)";
	}
	if (!text.starts_with("-----BEGIN OPENSSH PRIVATE KEY-----") || !is_encrypted(text)) {
		return "not a private key in OpenSSH's format, encrypted with a passphrase";
	}
	const auto allowed = allowances();
	if (!allowed) {
		return "/" + std::string{ALLOWED_KEYS} + " can't be read, or doesn't require clearance 2 or lower";
	}
	if (!users_files::prepare(text)) {
		return "/users can't be written (25 files at most)";
	}
	const auto key = public_key_in(users_files::NEW);
	if (key.empty()) {
		fs::remove(users_files::NEW);
		return "not a private key in OpenSSH's format";
	}
	// another key than was allowed: an administrator has to allow it again.
	// First, so that the old one never stays allowed
	if (allowed_lines::granted_to(*allowed, name) && !allowed_lines::has_key(*allowed, name, key)
		&& !replace_allowances(allowed_lines::without(*allowed, name))) {
		fs::remove(users_files::NEW);
		return "/" + std::string{ALLOWED_KEYS} + " can't be written";
	}
	return users_files::put_at(users_files::sudo_key(name)) ? std::string{} : "/users can't be written (25 files at most)";
}

// Whether every line is a public key ("ssh-ed25519 AAAA... comment"), a comment or empty
bool are_public_keys(std::string_view text)
{
	while (!text.empty()) {
		const auto line = text.substr(0, text.find('\n'));
		text.remove_prefix(std::min(line.size() + 1, text.size()));
		if (line.find_first_not_of(" \t\r") == std::string_view::npos || line.starts_with('#')) {
			continue;
		}
		const auto type_end = std::min(line.find(' '), line.size());
		const auto rest = line.substr(std::min(type_end + 1, line.size()));
		const std::string type{line.substr(0, type_end)};
		const std::string base64{rest.substr(0, rest.find_first_of(" \r"))};
		ssh_key key = nullptr;
		const bool is_key = ssh_pki_import_pubkey_base64(base64.c_str(), ssh_key_type_from_name(type.c_str()), &key) == SSH_OK;
		ssh_key_free(key);
		if (!is_key) {
			return false;
		}
	}
	return true;
}

std::string change_ssh_keys(const Caller &caller, const userenv::User &user, const std::vector<std::string> &words)
{
	const auto &name = words[0];
	const auto &keys = words[2];
	if (const auto why = why_not_changed_by(caller, user, name, words[1]); !why.empty()) {
		return why;
	}
	if (name.size() > users_files::MOST_NAME) {
		return "a name of more than 8 characters has no place for its keys (/users/NAME.pub)";
	}
	if (!are_public_keys(keys)) {
		return "not all of it is public keys, a line each (ssh-ed25519 AAAA...)";
	}
	const auto path = users_files::ssh_keys(name);
	if (keys.empty()) {
		return !fs::exists(path) || fs::remove(path) ? std::string{} : "/" + path + " can't be removed";
	}
	return users_files::prepare(keys) && users_files::put_at(path) ? std::string{} : "/users can't be written (25 files at most)";
}

std::string allow(const Caller &caller, const std::vector<std::string> &words)
{
	const auto &name = words[0];
	if (!is_administrator(caller)) {
		return "requires clearance 3";
	}
	const auto allowed = allowances();
	if (!allowed) {
		return "/" + std::string{ALLOWED_KEYS} + " can't be read, or doesn't require clearance 2 or lower";
	}
	const auto before = allowed_lines::granted_to(*allowed, name);
	if (before && *before < caller.clearance) {
		return "the key of " + name + " may grant clearance " + std::to_string(*before) + ", more privilege than yours ("
			+ std::to_string(caller.clearance) + ")";
	}
	if (words[1] == "none") {
		return replace_allowances(allowed_lines::without(*allowed, name)) ? std::string{} : "/etc can't be written";
	}
	const auto clearance = words[1].size() == 1 ? static_cast<std::uint32_t>(words[1][0]) - '0' : programs::CLEARANCE_LOWEST + 1;
	if (clearance < programs::CLEARANCE_DAEMONS || clearance < caller.clearance || clearance > programs::CLEARANCE_LOWEST) {
		return "a clearance from your own (" + std::to_string(caller.clearance) + ", at least 2) to 9, or none";
	}
	const auto path = users_files::sudo_key(name);
	const auto key = users_files::is_ours(path) ? public_key_in(path) : std::string{};
	if (key.empty()) {
		return name + " has no key: sudokey -u " + name;
	}
	return replace_allowances(allowed_lines::with(*allowed, name, clearance, key)) ? std::string{} : "/etc can't be written";
}

} // namespace sudod::user_requests::detail

namespace sudod::user_requests {

Caller caller(const std::uint32_t program, const std::uint32_t clearance)
{
	programs::User user{};
	return {clearance, programs::user(program, user) ? std::optional{user.uid} : std::nullopt};
}

std::string carry_out(const Caller &caller, const sudo::protocol::Frame &frame)
{
	using Kind = sudo::protocol::Kind;
	const auto words = sudo::protocol::decode_words(frame.payload);
	if (!words || words->size() != (frame.kind == Kind::ALLOW ? 2u : 3u)) {
		return "a request sudod doesn't know";
	}
	const auto &name = words->front();
	userenv::User user{};
	if (!userenv::find_user(name, user)) {
		return "no such user";
	}
	const auto why = frame.kind == Kind::PASSWORD ? detail::change_password(caller, user, *words)
		: frame.kind == Kind::KEY ? detail::change_key(caller, user, *words)
		: frame.kind == Kind::SSH_KEYS ? detail::change_ssh_keys(caller, user, *words) : detail::allow(caller, *words);
	if (why.empty()) {
		if (frame.kind == Kind::ALLOW) {
			qos::runtime::println("sudod: the key of {} may now grant: {}", name, words->back());
		} else {
			qos::runtime::println("sudod: {} of {} changed", frame.kind == Kind::PASSWORD ? "password" : frame.kind == Kind::KEY ? "key" : "SSH keys", name);
		}
	}
	return why;
}

} // namespace sudod::user_requests
